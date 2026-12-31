// A stand-in for Fallout4.exe that runs the finished plugin file from start to end, the way F4SE 0.6.23 does:
//   1. the plugin is loaded before the game has made its settings
//   2. the settings, the window and the Direct3D device appear, at the same offsets as in Fallout 4 1.10.163
//   3. F4SE says "input loaded" from the main thread and "game loaded" from another one
//   4. real key presses and mouse clicks open the window and use every tab
// Usage: fake_game <EngineInspector.dll> <data folder> <work folder>
#include "../src/core/function_db.h"
#include "../src/core/ini_file.h"
#include "../src/core/function_db.h"
#include "../src/core/perf.h"
#include "../src/plugin/f4se.h"
#include "check.h"

#include <windows.h>
#include <bcrypt.h>
#include <d3d11.h>

#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <thread>

namespace fs = std::filesystem;
using namespace fo4;

// Fallout 4's data ends about 0x6A90000 bytes after the start of the exe. This makes the test exe as large in memory,
// so the plugin finds everything at the offsets it expects.
struct StandInBase { virtual ~StandInBase() = default; virtual int Number() const { return 1; } };
struct StandInClass : StandInBase { int Number() const override { return 2; } };
static StandInBase* volatile g_object = new StandInClass;

static uint8_t g_space[0x6A00000];
static uint64_t g_base;
static std::string g_out;

static uint8_t* At(uint32_t offset)
{
    uint8_t* p = reinterpret_cast<uint8_t*>(g_base + offset);
    if (p < g_space || p + 64 > g_space + sizeof g_space) {
        std::printf("offset %X is outside the stand-in's memory\n", offset);
        std::exit(3);
    }
    return p;
}

struct Setting { uint64_t table, value; const char* key; };
struct Node { Setting* item; Node* next; };
struct Collection { uint8_t head[0x118]; Node first; };
static Collection g_ini, g_prefs;

static void AddSetting(Collection& to, uint32_t offset, const char* key, uint64_t value)
{
    auto* s = reinterpret_cast<Setting*>(At(offset));
    *s = { 1, value, key };
    if (!to.first.item)
        to.first.item = s;
    else
        to.first.next = new Node{ s, to.first.next };
}

// The code the plugin will count and find: a real function at the address of Main::OnIdle.
static volatile LONG64 g_ran;
static constexpr uint32_t kOnIdle = 0xD38E60, kAllocate = 0x1B0EFD0;

static bool g_hitch;               // the next frame has to attach new cells
static void AttachCells() { Sleep(g_hitch ? 150 : 0); }
static void OtherWork() {}
static constexpr uint32_t kGodRays = 0x38C9EE8, kGodRaysReader = 0x2878580;
static bool g_busy;                // the drawing takes real time, and more of it with god rays
static void Wait(double ms)
{
    LARGE_INTEGER unit, start, now;
    QueryPerformanceFrequency(&unit);
    QueryPerformanceCounter(&start);
    do
        QueryPerformanceCounter(&now);
    while (static_cast<double>(now.QuadPart - start.QuadPart) * 1000 < ms * static_cast<double>(unit.QuadPart));
}
static void DrawWorld() { Wait(!g_busy ? 0 : *At(kGodRays + 8) ? 5 : 4); }
static void Run(int stage) { reinterpret_cast<void (*)()>(At(kStages[static_cast<size_t>(stage)].offset))(); }

static void PlaceCode(uint32_t classTable)
{
    uint8_t* f = At(kOnIdle);
    DWORD old;
    VirtualProtect(f, 4096, PAGE_EXECUTE_READWRITE, &old);
    const uint64_t counter = reinterpret_cast<uint64_t>(&g_ran);
    const uint8_t start[] = { 0x48, 0x83, 0xEC, 0x28, 0x48, 0xB8 };                                  // sub rsp, 28h; mov rax, counter
    const uint8_t rest[] = { 0xF0, 0x48, 0xFF, 0x00, 0xB8, 0xD2, 0x04, 0, 0, 0x48, 0x83, 0xC4, 0x28, 0xC3 };   // lock inc [rax]; mov eax, 1234; add rsp; ret
    std::memcpy(f, start, sizeof start);
    std::memcpy(f + sizeof start, &counter, 8);
    std::memcpy(f + sizeof start + 8, rest, sizeof rest);

    // The other functions that recordings time.
    for (int i = 1; i < StHooked; ++i) {
        const Stage& stage = kStages[static_cast<size_t>(i)];
        uint8_t* at = At(stage.offset);
        VirtualProtect(at, stage.size, PAGE_EXECUTE_READWRITE, &old);
        std::memset(at, 0x90, stage.size);
        void (*body)() = i == StAttach ? &AttachCells : i == StDrawWorld ? &DrawWorld : &OtherWork;
        const uint8_t code[] = { 0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xE0 };       // mov rax, body; jmp rax
        std::memcpy(at, code, sizeof code);
        std::memcpy(at + 2, &body, 8);
    }

    // What reads the god rays setting.
    VirtualProtect(At(kGodRaysReader), 24, PAGE_EXECUTE_READWRITE, &old);
    std::memset(At(kGodRaysReader), 0x90, 24);
    At(kGodRaysReader)[23] = 0xC3;

    // Another "mod" has replaced MemoryManager::Allocate: a jump to a stub, and from there into its DLL.
    uint8_t* stub = nullptr;
    for (uint64_t near_ = g_base + 0x8000000; !stub && near_ < g_base + 0x70000000; near_ += 0x100000)
        stub = static_cast<uint8_t*>(VirtualAlloc(reinterpret_cast<void*>(near_), 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    CHECK(stub != nullptr);
    const uint64_t target = reinterpret_cast<uint64_t>(GetProcAddress(GetModuleHandleA("d3d11.dll"), "D3D11CreateDevice"));
    const uint8_t jump[] = { 0xFF, 0x25, 0, 0, 0, 0 };
    std::memcpy(stub, jump, sizeof jump);
    std::memcpy(stub + 6, &target, 8);
    uint8_t* allocate = At(kAllocate);
    const int32_t distance = static_cast<int32_t>(stub - (allocate + 5));
    allocate[0] = 0xE9;
    std::memcpy(allocate + 1, &distance, 4);

    // And it has swapped an entry in a class's function table.
    auto* entries = reinterpret_cast<uint64_t*>(At(classTable));
    entries[0] = g_base + kOnIdle;
    entries[1] = target;
}

// ---- Window and input -----------------------------------------------------------------------------------------------

static HWND g_window;
static IDXGISwapChain* g_chain;
static ID3D11Device* g_device;
static ID3D11DeviceContext* g_context;
static int g_gameKeys;             // key presses that reached the game

static LRESULT CALLBACK GameProc(HWND window, UINT message, WPARAM w, LPARAM l)
{
    g_gameKeys += message == WM_KEYDOWN;
    return DefWindowProcA(window, message, w, l);
}

static UINT g_interval;            // what the game asks for: 1 waits for the screen
static void Frame()
{
    MSG m;
    while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageA(&m);
    }
    const LONG64 before = g_ran;
    CHECK(reinterpret_cast<int (*)()>(At(kOnIdle))() == 1234);   // the "game" runs its loop, counted or not
    CHECK(g_ran == before + 1);
    Run(StScripts);
    Run(StDrawWorld);
    reinterpret_cast<void (*)()>(At(kGodRaysReader))();
    if (g_hitch)
        std::thread([] { Run(StAttach); }).join(), g_hitch = false;
    ID3D11Texture2D* back = nullptr;
    ID3D11RenderTargetView* view = nullptr;
    g_chain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back));
    g_device->CreateRenderTargetView(back, nullptr, &view);
    const float color[] = { 0.24f, 0.20f, 0.16f, 1 };
    g_context->ClearRenderTargetView(view, color);
    g_chain->Present(g_interval, 0);
    view->Release();
    back->Release();
}

static void Frames(int n)
{
    for (int i = 0; i < n; ++i)
        Frame(), Sleep(4);
}

static std::vector<uint8_t> Picture(const char* name = nullptr)
{
    ID3D11Texture2D *back = nullptr, *copy = nullptr;
    g_chain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back));
    D3D11_TEXTURE2D_DESC d;
    back->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING, d.BindFlags = 0, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    g_device->CreateTexture2D(&d, nullptr, &copy);
    g_context->CopyResource(copy, back);
    D3D11_MAPPED_SUBRESOURCE map{};
    g_context->Map(copy, 0, D3D11_MAP_READ, 0, &map);
    std::vector<uint8_t> pixels(size_t(d.Width) * d.Height * 3);
    for (UINT y = 0; y < d.Height; ++y)
        for (UINT x = 0; x < d.Width; ++x)
            std::memcpy(&pixels[(size_t(y) * d.Width + x) * 3], static_cast<const uint8_t*>(map.pData) + y * map.RowPitch + x * 4, 3);
    g_context->Unmap(copy, 0);
    copy->Release();
    back->Release();
    if (name) {
        std::ofstream out(fs::path(g_out) / name, std::ios::binary);
        out << "P6\n" << d.Width << " " << d.Height << "\n255\n";
        out.write(reinterpret_cast<const char*>(pixels.data()), static_cast<std::streamsize>(pixels.size()));
    }
    return pixels;
}

static bool Shown()
{
    const auto p = Picture();
    size_t dark = 0;
    for (size_t i = 0; i < p.size(); i += 3)
        dark += p[i] < 45 && p[i + 1] < 50 && p[i + 2] < 55;
    return dark * 3 > p.size() / 3;
}

static void Mouse(DWORD flags, LONG x = 0, LONG y = 0)
{
    INPUT i{};
    i.type = INPUT_MOUSE;
    i.mi = { x, y, 0, flags, 0, 0 };
    SendInput(1, &i, sizeof i);
    Frames(3);
}

static void Press(WORD key)
{
    for (const DWORD flags : { 0ul, static_cast<unsigned long>(KEYEVENTF_KEYUP) }) {
        INPUT i{};
        i.type = INPUT_KEYBOARD;
        i.ki.wVk = key;
        i.ki.wScan = static_cast<WORD>(MapVirtualKeyA(key, MAPVK_VK_TO_VSC));
        i.ki.dwFlags = flags;
        SendInput(1, &i, sizeof i);
        Frames(3);
    }
}

static POINT g_pointer = { 640, 360 };      // the plugin starts its pointer in the middle

static void Click(LONG x, LONG y)
{
    Mouse(MOUSEEVENTF_MOVE, x - g_pointer.x, y - g_pointer.y);
    g_pointer = { x, y };
    Mouse(MOUSEEVENTF_LEFTDOWN);
    Mouse(MOUSEEVENTF_LEFTUP);
    Frames(3);
}

static std::string Text(const fs::path& path)
{
    std::string text;
    ReadFile(path.string(), text);
    return text;
}

static bool WaitFor(const std::function<bool()>& ready)
{
    for (int i = 0; i < 1500; ++i) {
        if (ready())
            return true;
        Frames(2);
    }
    return false;
}

static bool Has(const std::string& text, const char* part)
{
    if (text.find(part) != std::string::npos)
        return true;
    std::printf("missing: %s\n", part);
    return false;
}

// ---- F4SE -----------------------------------------------------------------------------------------------------------

static void (*g_handler)(F4SEMessage*);

// The exe's own list of functions, as large as the real one and in the same place in its header.
static void PlaceFunctionList(const fs::path& data)
{
    FunctionDatabase functions;
    std::string error;
    CHECK(functions.Load((data / "fo4_functions.bin").string(), error));
    constexpr uint32_t kList = 0x6600000;
    auto* list = reinterpret_cast<RUNTIME_FUNCTION*>(At(kList));
    DWORD old, count = 0;
    for (uint32_t f = 0; f < functions.Count(); ++f)
        if (functions.Size(f) >= 16)
            list[count++] = { functions.Offset(f), functions.Offset(f) + functions.Size(f), { 0x65FFF00 } };
    auto* header = reinterpret_cast<IMAGE_NT_HEADERS64*>(g_base + static_cast<uint64_t>(reinterpret_cast<IMAGE_DOS_HEADER*>(g_base)->e_lfanew));
    IMAGE_DATA_DIRECTORY& directory = header->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    VirtualProtect(&directory, sizeof directory, PAGE_READWRITE, &old);
    directory = { kList, count * static_cast<DWORD>(sizeof(RUNTIME_FUNCTION)) };
    CHECK(kList + directory.Size < 0x6A00000);
}

static int g_launch;               // 0: the full test. 1 to 3: short sessions after each other, the first two "crash"

static std::vector<std::string> Recordings(const fs::path& user)
{
    std::vector<std::string> names;
    for (const auto& file : fs::directory_iterator(user / "F4SE"))
        if (const std::string name = file.path().filename().string(); name.starts_with("EngineInspector_performance_"))
            names.push_back(name);
    std::sort(names.begin(), names.end());
    return names;
}

static void ShortSession(const fs::path& user)
{
    const fs::path log = user / "F4SE" / "EngineInspector.log";
    CHECK(Has(Text(log), "Ready."));
    CHECK_EQUAL(Has(Text(log), "so the next one uses fewer timers"), g_launch > 1);
    Press(VK_F8);
    CHECK(Has(Text(log), g_launch == 1 ? "Recording started with 41 of 41 timers." : g_launch == 2 ? "Recording started with 29 of 29 timers." : "Recording started with 0 of 0 timers."));
    CHECK_EQUAL(At(kStages[StActor].offset)[0] == 0x48, g_launch > 1);
    CHECK_EQUAL(At(kStages[StFrame].offset)[0] == 0xE9, g_launch < 3);
    if (g_launch == 1) {
        Frames(800);                           // long enough for a first save, which has to survive the "crash"
        CHECK(WaitFor([&] { return Recordings(user).size() == 1; }));
        return;
    }
    Frames(80);
    g_hitch = true;
    Frames(20);
    if (g_launch == 2)
        return;
    CHECK(Has(Text(user / "F4SE" / "EngineInspector_previous_2.log"), "41 of 41"));
    DestroyWindow(g_window);                   // quits without stopping the recording
    const auto files = Recordings(user);
    CHECK_EQUAL(files.size(), 2u);
    const std::string history = Text(user / "F4SE" / "EngineInspector_history.tsv");
    CHECK_EQUAL(ParseHistory(history).size(), 1u);             // from the first session, which was long enough and "crashed"
    const std::string text = Text(user / "F4SE" / files.back());
    CHECK(Has(text, "no functions are timed"));
    CHECK(Has(text, "Frames are measured from picture to picture"));
    CHECK(Has(text, "1 active plugins; loaded "));
    CHECK(Has(text, "Settings changed since the recording before: fUpdateBudgetMS:Papyrus 1.5 > 3.5"));
    CHECK(Has(text, "ms instead of"));
    CHECK(Has(Text(user / "F4SE" / "EngineInspector_recorder.txt"), "recording=0"));
}

static bool RunMain(const fs::path& plugin, const fs::path& data)
{
    g_base = reinterpret_cast<uint64_t>(GetModuleHandleA(nullptr));
    const fs::path game = fs::path(g_out) / "game", user = fs::path(g_out) / "user", local = fs::path(g_out) / "local";
    fs::remove_all(game), fs::remove_all(local);
    if (g_launch < 2)
        fs::remove_all(user);
    const fs::path plugins = game / "Data" / "F4SE" / "Plugins";
    fs::create_directories(plugins / "EngineInspector");
    fs::create_directories(user);
    fs::create_directories(local);
    fs::copy_file(plugin, plugins / "EngineInspector.dll");
    fs::copy_file(data / "EngineInspector.ini", plugins / "EngineInspector.ini");
    for (const char* file : { "fo4_functions.bin", "fo4_settings.tsv", "fo4_tables.tsv" })
        fs::copy_file(data / file, plugins / "EngineInspector" / file);
    std::ofstream(user / "Fallout4.ini") << "[General]\niNumHWThreads=8\nuGridsToLoad=5\niMadeUpName=1\nbUseThreadedParticleSystem=1\n[Papyrus]\nfUpdateBudgetMS=1.2\n";
    std::ofstream(user / "Fallout4Custom.ini") << "[General]\nuGridsToLoad=9\n[Papyrus]\nfUpdateBudgetMS=2.4\n";
    std::ofstream(user / "Fallout4Prefs.ini") << "[General]\nuGridsToLoad=7\n";
    std::ofstream(local / "Plugins.txt") << "*Active.esp\nInactive.esp\n";
    std::ofstream(game / "Data" / "Active.ini") << "[Papyrus]\nfUpdateBudgetMS=3.5\n";
    std::ofstream(game / "Data" / "Inactive.ini") << "[Papyrus]\nfUpdateBudgetMS=9\n";
    fs::current_path(game);

    // 1. Load the plugin. Nothing of the game exists yet.
    const HMODULE module = LoadLibraryA((plugins / "EngineInspector.dll").string().c_str());
    CHECK(module != nullptr);
    if (!module)
        return false;
    const auto query = reinterpret_cast<bool (*)(const F4SEInterface*, PluginInfo*)>(GetProcAddress(module, "F4SEPlugin_Query"));
    const auto load = reinterpret_cast<bool (*)(const F4SEInterface*)>(GetProcAddress(module, "F4SEPlugin_Load"));
    static F4SEMessagingInterface messaging{};
    messaging.interfaceVersion = 1;
    messaging.RegisterListener = [](uint32_t, const char* sender, void (*h)(F4SEMessage*)) { g_handler = h; return std::strcmp(sender, "F4SE") == 0; };
    F4SEInterface f4se{};
    f4se.f4seVersion = 0x00060170;             // 0.6.23
    f4se.runtimeVersion = kRuntime_1_10_163;
    f4se.QueryInterface = [](uint32_t id) -> void* { return id == kF4SEMessaging ? &messaging : nullptr; };
    f4se.GetPluginHandle = []() -> uint32_t { return 1; };
    PluginInfo info{};
    CHECK(query(&f4se, &info));
    CHECK(load(&f4se));
    CHECK(g_handler != nullptr);
    if (!g_handler)
        return false;

    // 2. The game starts up.
    float budget = g_launch == 2 ? 1.5f : 3.5f;
    uint32_t bits;
    std::memcpy(&bits, &budget, 4);
    AddSetting(g_ini, 0x36D4898, "iNumHWThreads:General", 8);
    AddSetting(g_prefs, 0x36D9B48, "uGridsToLoad:General", 7);
    AddSetting(g_prefs, kGodRays, "bVolumetricLightingEnable:Display", 1);
    // The offsets of these two come from the real list.
    uint32_t settingOffset = 0;                // ends up as the last one's
    std::string settings = Text(data / "fo4_settings.tsv");
    for (const char* key : { "bUseThreadedParticleSystem:General", "fUpdateBudgetMS:Papyrus" }) {
        const size_t row = settings.find("\n" + std::string(key) + "\t");
        CHECK(row != std::string::npos);
        settingOffset = static_cast<uint32_t>(std::strtoul(settings.c_str() + row + 2 + std::strlen(key), nullptr, 16));
        AddSetting(g_ini, settingOffset, key, key[0] == 'f' ? bits : 1);
    }
    static std::string names[1200];
    for (uint32_t i = 0; i < 1200; ++i) {
        names[i] = "iFiller" + std::to_string(i) + ":General";
        AddSetting(g_ini, 0x3000000 + i * 0x18, names[i].c_str(), i);
    }
    *reinterpret_cast<Collection**>(At(0x5EDB528)) = &g_ini;
    *reinterpret_cast<Collection**>(At(0x5B5BE58)) = &g_prefs;
    static const char* files[] = { "Fallout4.ini", "Fallout4Custom.ini", "Fallout4Prefs.ini" };
    for (uint32_t i = 0; i < 3; ++i)
        *reinterpret_cast<const char**>(At(0x378E410 + i * 8)) = files[i];
    const std::string userText = user.string() + "\\", localText = local.string() + "\\";
    std::memcpy(At(0x5EDB640), userText.c_str(), userText.size() + 1);
    std::memcpy(At(0x5EDB530), localText.c_str(), localText.size() + 1);
    const std::string tables = Text(data / "fo4_tables.tsv");
    const size_t table = tables.find("\tTESObjectREFR (as TESForm)\n");
    CHECK(table != std::string::npos);
    const size_t row = tables.rfind('\n', table) + 1;
    PlaceCode(static_cast<uint32_t>(std::strtoul(tables.c_str() + row, nullptr, 16)));
    PlaceFunctionList(data);
    {   // fingerprints of the stand-in's own code, one of them wrong, as if a mod had changed that function
        std::ofstream out(plugins / "EngineInspector" / "fo4_fingerprints.tsv");
        for (const uint32_t offset : { kOnIdle, kOnIdle + 8, kAllocate }) {
            uint8_t hash[32];
            BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, At(offset), 16, hash, 32);
            hash[0] ^= offset == kAllocate;
            out << std::hex << offset << "\t" << std::dec << 16 << "\t";
            char two[3];
            for (const uint8_t b : hash)
                std::snprintf(two, 3, "%02x", b), out << two;
            out << "\n";
        }
    }

    // The menus, and a player who stands somewhere.
    static struct { uint8_t head[0x1E0]; uint32_t menus; } ui{};
    static struct { uint8_t head[0xB8]; void* cell; uint8_t gap[0x10]; float at[3]; } player{};
    static struct { uint8_t head[0x14]; uint32_t id; uint8_t gap[0x28]; uint8_t flags; } cell{};
    cell.id = 0x0000DF42, player.cell = &cell, player.at[0] = 1234, player.at[1] = -567, player.at[2] = 89;
    *reinterpret_cast<void**>(At(0x58D0898)) = &ui;
    *reinterpret_cast<void**>(At(0x5AA4388)) = &player;
    fs::create_directories(user / "F4SE");
    std::ofstream(user / "F4SE" / "crash-2026-12-27-10-00-00.log") << "Fallout 4 v1.10.163\nUnhandled exception somewhere\n";
    if (!g_launch) {
        std::ofstream(user / "F4SE" / "EngineInspector.log") << "the session before\n";
        std::ofstream(user / "F4SE" / "EngineInspector_test_report.txt") << "the first round\n";
    }

    // The first message can come before there is a window.
    F4SEMessage message{ "F4SE", 0, 0, nullptr };
    for (uint32_t type = 0; type < 11; ++type)
        if (type != kMessageGameLoaded)
            message.type = type, g_handler(&message);

    WNDCLASSA kind{};
    kind.lpfnWndProc = &GameProc;
    kind.hInstance = GetModuleHandleA(nullptr);
    kind.lpszClassName = "Fallout4";
    RegisterClassA(&kind);
    g_window = CreateWindowExA(0, "Fallout4", "Fallout4", WS_POPUP | WS_VISIBLE, 0, 0, 1280, 720, nullptr, nullptr, kind.hInstance, nullptr);
    DXGI_SWAP_CHAIN_DESC d{};
    d.BufferCount = 1;
    d.BufferDesc = { 1280, 720, {}, DXGI_FORMAT_R8G8B8A8_UNORM, {}, {} };
    d.BufferUsage = 0x430;
    d.OutputWindow = g_window;
    d.SampleDesc.Count = 1;
    d.Windowed = TRUE;
    d.SwapEffect = DXGI_SWAP_EFFECT_SEQUENTIAL;
    d.Flags = 2;
    CHECK(SUCCEEDED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, &g_chain, &g_device, nullptr, &g_context)));
    static struct { HWND window; uint64_t gap[2]; IDXGISwapChain* chain; } renderWindow;
    renderWindow = { g_window, {}, g_chain };
    *reinterpret_cast<void**>(At(0x609BF90)) = &renderWindow;
    RAWINPUTDEVICE raw[] = { { 1, 6, 0, g_window }, { 1, 2, 0, g_window } };
    RegisterRawInputDevices(raw, 2, sizeof raw[0]);
    SetForegroundWindow(g_window);
    Frames(5);

    // 3. "Game loaded", from a loading thread, while the main thread keeps drawing.
    std::atomic<bool> sent = false;
    std::thread loader([&] {
        F4SEMessage m{ "F4SE", kMessageGameLoaded, 0, nullptr };
        g_handler(&m);
        g_handler(&m);
        sent = true;
    });
    while (!sent)
        Frame();
    loader.join();
    const fs::path log = user / "F4SE" / "EngineInspector.log";
    std::string text = Text(log);
    CHECK(Has(text, "F4SE 0.6.23"));
    CHECK(Has(text, "2 of 3 samples match"));
    CHECK(Has(text, "Trying again later"));
    CHECK(Has(text, "Ready."));

    if (g_launch) {
        ShortSession(user);
        return true;
    }

    // 4. Use it.
    CHECK(!Shown());
    const int keys = g_gameKeys;
    Press(VK_F7);
    CHECK(g_gameKeys == keys);
    CHECK(WaitFor([&] { return Has(Text(log), "Settings found") && Shown(); }));
    Frames(10);
    const auto first = Picture("game_1_ini.ppm");
    const fs::path report = user / "F4SE" / "EngineInspector_report.txt";
    for (const LONG x : { 750, 730, 765, 780 })     // Save report; its place depends on the font
        if (!fs::exists(report))
            Click(x, 126);
    text = Text(report);
    CHECK(Has(text, "Never used"));
    CHECK(Has(text, "Not a Fallout 4 setting"));
    CHECK(Has(text, "Wrong file"));
    CHECK(Has(text, "A mod changes this"));
    CHECK(Has(text, "Active.ini"));
    CHECK(text.find("Inactive.ini") == std::string::npos);
    CHECK(Has(text, "In game now: 3.5"));

    const std::string original = Text(user / "Fallout4.ini");
    const fs::path cleaned = user / "F4SE" / "EngineInspector_cleaned" / "Fallout4.ini";
    for (const LONG x : { 860, 840, 880, 820 })     // Make cleaned copies
        if (!fs::exists(cleaned))
            Click(x, 129);
    CHECK(Has(Text(cleaned), "; [Never used] iNumHWThreads=8"));
    CHECK(Has(Text(cleaned), "\niMadeUpName=1"));
    CHECK(Text(user / "Fallout4.ini") == original);

    Click(234, 96);                            // Settings
    Click(250, 129);
    for (const char c : std::string("FUPDATEBUDGETMS"))
        Press(static_cast<WORD>(c));
    Frames(5);
    Click(300, 192);                           // the second of three: Papyrus
    Frames(5);
    Picture("game_5_settings.ppm");
    Click(197, 514);                           // its value
    Press(VK_END);
    for (int i = 0; i < 8; ++i)
        Press(VK_BACK);
    Press('7');
    Press(VK_RETURN);
    const auto* budgetNow = reinterpret_cast<const float*>(At(settingOffset) + 8);
    CHECK(*budgetNow == 7.0f);
    CHECK(Has(Text(log), "Changed fUpdateBudgetMS:Papyrus from 3.5 to 7"));
    Picture("game_6_changed_setting.ppm");

    const auto beforeFunctions = Picture();
    Click(292, 96);                            // Functions
    CHECK(Picture() != beforeFunctions);
    CHECK(Picture() != first);
    Click(250, 135);
    for (const char c : std::string("0XD38E60"))
        Press(static_cast<WORD>(c));
    CHECK(g_gameKeys == keys);                 // typing stays in the window
    Frames(5);
    Click(200, 176);                           // the only result
    Frames(5);
    Click(569, 198);                           // Count calls
    CHECK(Has(Text(log), "Start counting Main::OnIdle"));
    CHECK(At(kOnIdle)[0] == 0xE9);
    Picture("game_2_functions.ppm");
    Frames(120);
    Click(362, 96);                            // Call counters
    Frames(60);
    Picture("game_3_counters.ppm");

    Click(462, 96);                            // Changed by mods
    Click(170, 126);                           // Scan
    CHECK(WaitFor([&] { return Text(log).find("Places changed by mods") != std::string::npos; }));
    Frames(10);
    Picture("game_4_changed.ppm");
    const fs::path list = user / "F4SE" / "EngineInspector_changed_by_mods.txt";
    for (const LONG x : { 440, 420, 430, 450 })
        if (!fs::exists(list))
            Click(x, 126);
    text = Text(list);
    CHECK(Has(text, "d3d11.dll\tMemoryManager::Allocate"));
    CHECK(Has(text, "Class table entry\td3d11.dll\tTESObjectREFR (as TESForm), entry 1"));
    CHECK(text.find("OnIdle") == std::string::npos);   // our own counter isn't a mod
    std::printf("%s", text.substr(0, 600).c_str());

    // Record while playing: two planted stutters.
    Press(VK_F7);
    CHECK(!Shown());
    const auto plain = Picture();
    Press(VK_F8);
    CHECK(g_gameKeys == keys);
    CHECK(Has(Text(log), "Recording started with 41 of 41 timers."));
    CHECK(Picture() != plain);                 // the line in the corner
    Frames(80);
    g_hitch = true;
    Frames(60);
    g_hitch = true;
    ui.menus = 1;
    Frames(60);
    ui.menus = 0;
    SendMessageA(g_window, WM_ACTIVATE, WA_INACTIVE, 0);       // Alt-Tab: the game stops until it's in front again
    Sleep(1200);
    SendMessageA(g_window, WM_ACTIVATE, WA_ACTIVE, 0);
    Frames(20);
    Picture("game_8_recording.ppm");
    Press(VK_F8);
    CHECK(Has(Text(log), "Recording stopped."));
    fs::path recording;
    for (const auto& file : fs::directory_iterator(user / "F4SE"))
        if (file.path().filename().string().starts_with("EngineInspector_performance_"))
            recording = file.path();
    text = Text(recording);
    std::printf("--- the recording\n%s---\n", text.c_str());
    CHECK(Has(text, "ms instead of"));
    CHECK(Has(text, "Adding and removing cells around you (other thread)"));
    CHECK(Has(text, "cell 0000DF42 at 1234, -567, 89"));
    CHECK(Has(text, ", in a menu"));
    const size_t longest = text.find("longest ");
    CHECK(longest != std::string::npos && std::atof(text.c_str() + longest + 8) < 1000);    // the time away isn't a stutter
    Press(VK_F7);
    CHECK(Shown());
    Click(546, 96);                            // Performance
    Frames(60);
    Picture("game_9_performance.ppm");

    // V-Sync on a 50 Hz screen. A speed test has to do without it, or both values would look the same.
    static struct { uint8_t head[0x1C]; uint32_t rate[2]; } renderer{ {}, { 50, 1 } };
    *reinterpret_cast<void**>(At(0x609BF80)) = &renderer;
    g_interval = 1;
    const ULONGLONG began = GetTickCount64();
    Frames(30);
    std::printf("30 frames with V-Sync took %llu ms\n", GetTickCount64() - began);
    Picture("game_13_vsync.ppm");

    // A speed test. The stand-in needs 1 ms less for a frame without god rays.
    for (const LONG x : { 293, 280, 310 })
        if (!Has(Text(log), "Speed test: bVol"))
            Click(x, 125);
    CHECK(Has(Text(log), "Speed test: bVolumetricLightingEnable:Display, 1 against 0"));
    Frames(30);
    CHECK_EQUAL(*At(kGodRays + 8), 1);         // nothing happens while the window is open
    Press(VK_F7);
    g_busy = true;
    const ULONGLONG limit = GetTickCount64() + 150000;
    bool other = false;
    for (int i = 0; Text(log).find("Speed test over") == std::string::npos && GetTickCount64() < limit; ++i)
        for (int n = 0; n < 50; ++n)
            Frame(), other |= !*At(kGodRays + 8);
    g_busy = false;
    CHECK(other);
    CHECK_EQUAL(*At(kGodRays + 8), 1);         // back to what it was
    CHECK_EQUAL(At(kGodRaysReader)[0], 0x90);
    Picture("game_11_speed_test_done.ppm");
    text = Text(user / "F4SE" / "EngineInspector_speed_tests.txt");
    std::printf("--- the speed test\n%s---\n", text.c_str());
    CHECK(Has(text, "0 is faster"));
    CHECK(Has(text, "Drawing the world and menus"));
    CHECK(!Has(text, "ran 0 times"));
    Press(VK_F7);
    Frames(40);
    Picture("game_12_speed_test.ppm");

    const fs::path test = user / "F4SE" / "EngineInspector_test_report.txt";
    const auto timers = [&] { const std::string l = Text(log); size_t n = 0; for (size_t at = 0; (at = l.find("adding timers", at)) != std::string::npos; ++at) ++n; return n; };
    for (const LONG x : { 602, 592, 612, 622 })     // Test, then Run the checks
        if (timers() < 3) {
            Click(x, 96), Click(180, 172);
            WaitFor([&] { return timers() == 3; });
        }
    CHECK(WaitFor([&] { return Has(Text(test), "PASS"); }));
    bool kept = false;
    for (const auto& file : fs::directory_iterator(user / "F4SE"))
        kept |= file.path().filename().string().starts_with("EngineInspector_test_report_before_") && Has(Text(file.path()), "the first round");
    CHECK(kept);
    Frames(10);
    Picture("game_10_test.ppm");
    text = Text(test);
    CHECK(Has(text, "PASS  Game code is 1.10.163: 2 of 3"));
    CHECK(Has(text, "PASS  Your INI files can be read"));
    CHECK(Has(text, "PASS  The function list fits your game"));
    CHECK(Has(text, "done  Finish one speed test"));
    CHECK(Has(text, "bVolumetricLightingEnable:Display: 1 against 0"));
    CHECK(Has(text, "PASS  INI lines with a known answer"));
    CHECK(Has(text, "PASS  A setting can be changed and put back"));
    CHECK(Has(text, "PASS  Counting calls"));
    CHECK(Has(text, "PASS  Timing the engine: 41 of 41"));
    CHECK(Has(text, "1280 x 720"));
    CHECK(Has(text, "Frame rate limit: V-Sync holds the game at 50 fps. Your screen refreshes 50 times a second. "));
    CHECK(Has(text, "done  Run through the city"));
    CHECK(Has(text, "-     Fire a weapon"));
    CHECK(Has(text, "Unhandled exception somewhere"));
    CHECK(Has(text, "the session before"));
    CHECK(Has(text, "---- EngineInspector_performance_"));
    CHECK(Has(text, "---- Active plugins\n\nActive.esp\n"));
    std::printf("--- the test report\n%s---\n", text.substr(0, 2600).c_str());
    CHECK(Has(text, "Game code check"));
    CHECK(Has(text, "only named by the game itself"));
    CHECK(text.find(", 0 of them only named") == std::string::npos);   // this exe has some type information of its own
    CHECK(Has(text, "\nEngineInspector.dll\n"));
    CHECK(Has(text, "TESObjectREFR (as TESForm), entry 1"));
    CHECK(Has(text, "Main::OnIdle()\t"));
    CHECK(Has(text, "A mod changes this") || Has(text, "Never used"));
    CHECK(Has(text, "uGridsToLoad:General\t7"));
    for (const uint32_t offset : { kStages[StScripts].offset, kStages[StAttach].offset })
        CHECK(At(offset)[0] == 0x48);          // no timers left behind
    Click(639, 96);                            // Help
    Picture("game_7_help.ppm");

    // Closing and opening again, on a "loading screen" that is drawn from another thread.
    Press(VK_F7);
    CHECK(!Shown());
    SetCursorPos(5, 5);
    Frames(3);
    POINT cursor{};
    GetCursorPos(&cursor);
    CHECK(cursor.x == 5 && cursor.y == 5);     // free again once the window is closed
    Press(VK_F7);
    CHECK(Shown());
    for (int i = 0; i < 20; ++i)
        Mouse(MOUSEEVENTF_MOVE, 200, 150);
    GetCursorPos(&cursor);
    CHECK(cursor.x >= 320 && cursor.x <= 960 && cursor.y >= 180 && cursor.y <= 540);   // held in the middle of the game
    std::atomic<bool> stop = false;
    std::thread screen([&] {
        while (!stop)
            g_chain->Present(0, 0), Sleep(1);
    });
    for (int i = 0; i < 200; ++i) {
        MSG m;
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE))
            TranslateMessage(&m), DispatchMessageA(&m);
        INPUT move{};
        move.type = INPUT_MOUSE;
        move.mi = { i % 2 ? 5 : -5, i % 3 ? 3 : -6, 0, MOUSEEVENTF_MOVE, 0, 0 };
        SendInput(1, &move, sizeof move);
        Sleep(2);
    }
    stop = true;
    screen.join();
    Frames(10);
    CHECK(Shown());
    Press(VK_F7);
    CHECK(Text(log).find("Error ") == std::string::npos);
    std::printf("--- the plugin's log\n%s---\n", Text(log).c_str());
    return true;
}

int main(int argc, char** argv)
{
    if (argc != 4 && argc != 5)
        return 2;
    g_launch = argc == 5 ? std::atoi(argv[4]) : 0;
    setvbuf(stdout, nullptr, _IONBF, 0);
    g_out = fs::absolute(argv[3]).string();
    fs::create_directories(g_out);
    const std::string plugin = fs::absolute(argv[1]).string(), data = fs::absolute(argv[2]).string(), again = (fs::path(g_out) / "again").string();
    char exe[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    RunMain(plugin, data);
    if (g_launch == 1 || g_launch == 2) {
        const int failed = Finish();
        TerminateProcess(GetCurrentProcess(), failed ? 1 : 77);   // as sudden as a crash
    }
    if (!g_launch) {                           // three more sessions; none of them ends its recording
        // First, quitting from the menu: the game sets a mark, and its main loop ends after that frame.
        const fs::path files = fs::path(g_out) / "user" / "F4SE";
        static struct { uint8_t head[0x24]; bool quit; } main{};
        *reinterpret_cast<void**>(At(0x5AA4278)) = &main;
        Press(VK_F8);
        Frames(30);
        CHECK(Has(Text(files / "EngineInspector_recorder.txt"), "recording=1"));
        main.quit = true;
        Frame();
        CHECK(Has(Text(files / "EngineInspector.log"), "The game is quitting."));
        CHECK(Has(Text(files / "EngineInspector_recorder.txt"), "recording=0"));
        CHECK(At(kStages[StScripts].offset)[0] == 0x48);
        DestroyWindow(g_window);
        for (const int launch : { 1, 2, 3 }) {
            std::printf("session %d\n", launch);
            const std::string line = "\"" + std::string(exe) + "\" \"" + plugin + "\" \"" + data + "\" \"" + again + "\" " + std::to_string(launch);
            std::string copy = line;
            STARTUPINFOA start{};
            start.cb = sizeof start;
            PROCESS_INFORMATION process{};
            CHECK(CreateProcessA(nullptr, copy.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &start, &process));
            WaitForSingleObject(process.hProcess, 120000);
            DWORD code = 0;
            GetExitCodeProcess(process.hProcess, &code);
            CHECK_EQUAL(code, static_cast<DWORD>(launch == 3 ? 0 : 77));
            CloseHandle(process.hProcess), CloseHandle(process.hThread);
        }
    }
    return Finish();                           // leaves with the plugin loaded and its hooks in place, like the game
}
