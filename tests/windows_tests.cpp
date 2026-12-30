// Runs the parts that need Windows: the INI rules, code hooks, the window on a real Direct3D device, and the plugin
// file itself. Usage: windows_tests <data folder> <EngineInspector.dll> <output folder>
#include "../src/plugin/call_counter.h"
#include "../src/plugin/f4se.h"
#include "../src/plugin/fallout4.h"
#include "../src/plugin/frame_timer.h"
#include "../src/plugin/memory.h"
#include "../src/plugin/overlay.h"
#include "../src/ui/inspector.h"
#include "check.h"
#include "fake_db.h"
#include "preview_link.h"

#include <d3d11.h>
#include <shlobj.h>
#include <MinHook.h>

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <thread>

namespace fs = std::filesystem;
using namespace fo4;

static std::string g_data, g_plugin, g_out;

// ---- INI files: our reading must match Windows' own -----------------------------------------------------------------

static void TestAgainstWindows()
{
    const char* text =
        "iOrphan=1\r\n[General]\r\n iA = 1 \r\niA=2\r\nIB=\"quoted\"\r\nsC='single'\r\nsD=\"half\r\nsE=a;b\r\nsF=\r\n;iG=9\r\n"
        "sH = spaced out \r\n[Other]\r\niA=3\r\n[general]\r\niA=4\r\niNew=5\r\n[ Padded ]\r\niP=6\r\n[Last\r\niL=7\r\n[Z]\r\niZ=0x10\r\niT=true\r\niN=-5\r\niM=12abc\r\n";
    const std::string path = (fs::absolute(g_out) / "rules.ini").string();
    std::ofstream(path, std::ios::binary) << text;
    const IniFile file = LoadIni("rules.ini", path);
    const auto ours = [&](const char* section, const char* key) -> std::string {
        for (const IniEntry& e : file.entries)
            if (!e.shadowed && EqualNoCase(e.section, section) && EqualNoCase(e.key, key))
                return e.value;
        return "<none>";
    };
    const char* sections[] = { "General", "Other", "Padded", "Last", "Z" };
    const char* keys[] = { "iOrphan", "iA", "iB", "sC", "sD", "sE", "sF", "iG", "sH", "iNew", "iP", "iL", "iZ", "iT", "iN", "iM" };
    for (const char* section : sections)
        for (const char* key : keys) {
            char windows[256];
            GetPrivateProfileStringA(section, key, "<none>", windows, sizeof windows, path.c_str());
            if (ours(section, key) != windows)
                std::printf("  [%s] %s\n", section, key);
            CHECK_EQUAL(ours(section, key), std::string(windows));
            std::string warning;
            const std::string value = ours(section, key);
            if (value != "<none>")
                CHECK_EQUAL(StoredValue("i", value, warning), std::to_string(static_cast<int>(GetPrivateProfileIntA(section, key, 0, path.c_str()))));
        }

    // What a "UTF-8 with BOM" file does.
    const std::string bom = (fs::absolute(g_out) / "bom.ini").string();
    std::ofstream(bom, std::ios::binary) << "\xEF\xBB\xBF[General]\r\niA=1\r\n[Other]\r\niA=2\r\n[General]\r\niA=3\r\n";
    CHECK_EQUAL(GetPrivateProfileIntA("General", "iA", 0, bom.c_str()), 3u);
    CHECK_EQUAL(GetPrivateProfileIntA("Other", "iA", 0, bom.c_str()), 2u);
}

// ---- The game's memory, faked ---------------------------------------------------------------------------------------

static void TestGameMemory()
{
    constexpr size_t kSize = 0x6100000;
    auto* image = static_cast<uint8_t*>(VirtualAlloc(nullptr, kSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    CHECK(image != nullptr);
    if (!image)
        return;
    const uint64_t base = reinterpret_cast<uint64_t>(image);
    Fallout4 game(base, kSize);
    CHECK(!game.Recognised());
    CHECK(game.SwapChain() == nullptr);

    struct Setting { uint64_t table, value; const char* key; };
    struct Node { Setting* item; Node* next; };
    struct Collection { uint8_t head[0x118]; Node first; };
    static Collection ini{}, prefs{};
    static Node nodes[4000];
    static std::string names[4000];
    const auto setting = [&](uint32_t offset, const char* key, uint64_t value) {
        auto* s = reinterpret_cast<Setting*>(image + offset);
        *s = { 0, value, key };
        return s;
    };
    const float rate = 2.5f;
    uint32_t rateBits;
    std::memcpy(&rateBits, &rate, 4);
    ini.first = { setting(0x36D4898, "iNumHWThreads:General", 8), &nodes[0] };
    nodes[0] = { setting(0x384FCB0, "iPresentInterval:Display", 0), &nodes[1] };   // the list on file has no section for this one
    nodes[1] = { setting(0x3000000, "fMadeUp:General", rateBits), &nodes[2] };
    nodes[2] = { setting(0x3000020, "sMadeUp:General", reinterpret_cast<uint64_t>("some text")), nullptr };
    Node* last = &nodes[2];
    for (int i = 3; i < 1500; ++i) {
        names[i] = "iFiller" + std::to_string(i) + ":General";
        nodes[i] = { setting(0x3100000 + i * 0x18, names[i].c_str(), static_cast<uint64_t>(i)), nullptr };
        last->next = &nodes[i];
        last = &nodes[i];
    }
    static Setting outside{ 0, 1, "bFromAMod:General" };
    static Node modNode{ &outside, nullptr };
    last->next = &modNode;
    prefs.first = { setting(0x36D9B48, "uGridsToLoad:General", 7), nullptr };
    *reinterpret_cast<Collection**>(image + 0x5EDB528) = &ini;
    *reinterpret_cast<Collection**>(image + 0x5B5BE58) = &prefs;

    const std::string folder = (fs::absolute(g_out) / "user").string() + "\\";
    fs::create_directories(folder);
    std::memcpy(image + 0x5EDB640, folder.c_str(), folder.size() + 1);
    const char* files[] = { "Fallout4.ini", "Fallout4Custom.ini", "Fallout4Prefs.ini" };
    for (int i = 0; i < 3; ++i)
        *reinterpret_cast<const char**>(image + 0x378E410 + i * 8) = files[i];
    std::ofstream(folder + files[0]) << "[General]\niNumHWThreads=8\nfMadeUp=2.5\niNotReal=1\nuGridsToLoad=5\n[Display]\niPresentInterval=1\n";
    std::ofstream(folder + files[1]) << "[General]\nuGridsToLoad=9\n";
    std::ofstream(folder + files[2]) << "[General]\nuGridsToLoad=7\n";

    CHECK(game.Recognised());
    CHECK_EQUAL(game.UserFolder(), folder);
    SettingDatabase db;
    CHECK(db.Load(g_data + "/fo4_settings.tsv"));
    game.LearnSettings(db);
    CHECK(db.Complete());
    CHECK(db.Find("bFromAMod", "General") == nullptr);
    CHECK(db.Find("iPresentInterval", "Display") != nullptr);
    CHECK_EQUAL(game.LiveValue(*db.Find("fMadeUp", "General")).value_or("?"), "2.5");
    CHECK_EQUAL(game.LiveValue(*db.Find("sMadeUp", "General")).value_or("?"), "some text");
    CHECK_EQUAL(game.LiveValue(*db.Find("uGridsToLoad", "General")).value_or("?"), "7");
    CHECK(!game.LiveValue(*db.Find("uExterior Cell Buffer", "General")));   // not in the fake memory

    const auto sources = game.ReadInis();
    CHECK_EQUAL(sources.size(), 3u);
    const Report report = CheckInis(sources, db, [&](const SettingInfo& s) { return game.LiveValue(s); });
    const auto headline = [&](size_t source, const char* key) {
        for (const Finding& f : report.findings)
            if (f.source == source && f.key == key)
                return f.headline;
        return std::string("?");
    };
    CHECK_EQUAL(headline(0, "iNumHWThreads"), "Never used");
    CHECK_EQUAL(headline(0, "iNotReal"), "Not a Fallout 4 setting");
    CHECK_EQUAL(headline(0, "uGridsToLoad"), "Overridden");
    CHECK_EQUAL(headline(1, "uGridsToLoad"), "Wrong file");
    CHECK_EQUAL(headline(2, "uGridsToLoad"), "Works");
    CHECK_EQUAL(headline(0, "iPresentInterval"), "Changed in game");
    CHECK(!game.SaveText("report.txt", "hello").empty());
    VirtualFree(image, 0, MEM_RELEASE);
    CHECK(!game.Recognised());                 // unreadable memory must not crash
    CHECK(!game.LiveValue(*db.Find("uGridsToLoad", "General")));
}

// ---- Code hooks -----------------------------------------------------------------------------------------------------

extern "C" __declspec(noinline) double Mixed(int a, double b, float c, long long d, int e, double f)
{
    volatile double x = a + b * c;
    for (int i = 0; i < 3; ++i)
        x = x + static_cast<double>(d) - e * f;
    return x;
}

extern "C" __declspec(noinline) int Hooked(int a)
{
    volatile int x = a;
    for (int i = 0; i < a; ++i)
        x = x * 3 + i;
    return x;
}

static uint32_t SizeOf(uint64_t function)
{
    DWORD64 image = 0;
    const RUNTIME_FUNCTION* entry = RtlLookupFunctionEntry(function, &image, nullptr);
    return entry ? entry->EndAddress - entry->BeginAddress : 64;
}

static void TestCounters()
{
    CallCounters counters;
    std::string error;
    auto* const volatile call = &Mixed;
    const uint64_t address = reinterpret_cast<uint64_t>(&Mixed);
    const double expected = call(1, 2.5, 3.5f, 1ll << 40, 7, 0.25);
    CHECK(counters.Start(address, SizeOf(address), error));
    std::printf("%s", error.c_str());
    for (int i = 0; i < 1000; ++i)
        CHECK(call(1, 2.5, 3.5f, 1ll << 40, 7, 0.25) == expected);
    uint64_t calls = 0, from = 0;
    CHECK(counters.Sample(address, calls, from));
    CHECK_EQUAL(calls, 1000u);
    CHECK_EQUAL(ModuleAt(from), "windows_tests.exe");

    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t)
        threads.emplace_back([call] { for (int i = 0; i < 50000; ++i) call(i, 1, 1, 1, 1, 1); });
    for (std::thread& t : threads)
        t.join();
    counters.Sample(address, calls, from);
    CHECK_EQUAL(calls, 201000u);

    counters.Stop(address);
    CHECK(!counters.Sample(address, calls, from));
    CHECK(call(1, 2.5, 3.5f, 1ll << 40, 7, 0.25) == expected);
    CHECK(counters.Start(address, SizeOf(address), error));
    call(1, 1, 1, 1, 1, 1);
    counters.Sample(address, calls, from);
    CHECK_EQUAL(calls, 1u);
    counters.Stop(address);
    CHECK(!counters.Start(16, 100, error));    // unreadable
}

static void TestPatchScan()
{
    const uint64_t base = reinterpret_cast<uint64_t>(GetModuleHandleA(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const uint64_t size = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew)->OptionalHeader.SizeOfImage;
    const uint64_t hooked = reinterpret_cast<uint64_t>(&Hooked), mixed = reinterpret_cast<uint64_t>(&Mixed);
    std::vector<FakeFunction> list = { { static_cast<uint32_t>(hooked - base), SizeOf(hooked), "Hooked", {} },
                                       { static_cast<uint32_t>(mixed - base), SizeOf(mixed), "Mixed", {} } };
    if (list[0].offset > list[1].offset)
        std::swap(list[0], list[1]);
    FunctionDatabase db;
    std::string error;
    CHECK(db.Parse(PackFunctions(list), error));
    const auto owner = [&](uint64_t a) { return OwnerOfCode(a, base, size); };
    CHECK_EQUAL(FindPatches(reinterpret_cast<const uint8_t*>(base), size, base, db, owner).size(), 0u);

    void* original = nullptr;
    void* target = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlGetLastWin32Error"));
    MH_Initialize();
    CHECK(MH_CreateHook(reinterpret_cast<void*>(hooked), target, &original) == MH_OK);
    CHECK(MH_EnableHook(reinterpret_cast<void*>(hooked)) == MH_OK);
    const auto found = FindPatches(reinterpret_cast<const uint8_t*>(base), size, base, db, owner);
    CHECK_EQUAL(found.size(), 1u);
    if (!found.empty()) {
        CHECK_EQUAL(Lower(found[0].owner), "ntdll.dll");
        CHECK(found[0].kind == CodePatch::Function);
        CHECK_EQUAL(db.Name(found[0].function), "Hooked");
    }
    MH_DisableHook(reinterpret_cast<void*>(hooked));
    CHECK_EQUAL(FindPatches(reinterpret_cast<const uint8_t*>(base), size, base, db, owner).size(), 0u);
}

// ---- The window on a real device ------------------------------------------------------------------------------------

static int g_gameRaw, g_gameChars;

static double PartMatching(const std::vector<uint8_t>& pixels, const std::function<bool(const uint8_t*)>& test)
{
    size_t n = 0;
    for (size_t i = 0; i + 2 < pixels.size(); i += 3)
        n += test(&pixels[i]);
    return static_cast<double>(n) * 3 / static_cast<double>(pixels.size());
}
static bool Dark(const uint8_t* p) { return p[0] < 45 && p[1] < 50 && p[2] < 55; }
static bool Bright(const uint8_t* p) { return p[0] > 130 && p[1] > 130 && p[2] > 130; }

static UINT SendMouse(DWORD flags, LONG x, LONG y)
{
    INPUT i{};
    i.type = INPUT_MOUSE;
    i.mi = { x, y, 0, flags, 0, 0 };
    return SendInput(1, &i, sizeof i);
}

static UINT SendKey(WORD key, bool down)
{
    INPUT i{};
    i.type = INPUT_KEYBOARD;
    i.ki.wVk = key;
    i.ki.wScan = static_cast<WORD>(MapVirtualKeyA(key, MAPVK_VK_TO_VSC));
    i.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
    return SendInput(1, &i, sizeof i);
}

static LRESULT CALLBACK GameProc(HWND window, UINT message, WPARAM w, LPARAM l)
{
    g_gameRaw += message == WM_INPUT;
    g_gameChars += message == WM_CHAR;
    return DefWindowProcA(window, message, w, l);
}

struct Screen {
    HWND window = nullptr;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    IDXGISwapChain* chain = nullptr;

    void Frame()
    {
        MSG m;
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageA(&m);
        }
        ID3D11Texture2D* back = nullptr;
        ID3D11RenderTargetView* view = nullptr;
        chain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back));
        device->CreateRenderTargetView(back, nullptr, &view);
        const float color[] = { 0.24f, 0.20f, 0.16f, 1 };
        context->ClearRenderTargetView(view, color);
        context->OMSetRenderTargets(1, &view, nullptr);
        CHECK(SUCCEEDED(chain->Present(0, 0)));
        ID3D11RenderTargetView* after = nullptr;
        context->OMGetRenderTargets(1, &after, nullptr);
        CHECK(after == view);                  // the game's own state must survive
        if (after)
            after->Release();
        context->OMSetRenderTargets(0, nullptr, nullptr);
        view->Release();
        back->Release();
    }

    std::vector<uint8_t> Capture(const char* file)
    {
        ID3D11Texture2D *back = nullptr, *copy = nullptr;
        chain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back));
        D3D11_TEXTURE2D_DESC d;
        back->GetDesc(&d);
        d.Usage = D3D11_USAGE_STAGING;
        d.BindFlags = 0;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        device->CreateTexture2D(&d, nullptr, &copy);
        context->CopyResource(copy, back);
        D3D11_MAPPED_SUBRESOURCE map{};
        context->Map(copy, 0, D3D11_MAP_READ, 0, &map);
        std::vector<uint8_t> pixels(size_t(d.Width) * d.Height * 3);
        for (UINT y = 0; y < d.Height; ++y)
            for (UINT x = 0; x < d.Width; ++x)
                for (int k = 0; k < 3; ++k)
                    pixels[(size_t(y) * d.Width + x) * 3 + k] = static_cast<const uint8_t*>(map.pData)[y * map.RowPitch + x * 4 + k];
        context->Unmap(copy, 0);
        copy->Release();
        back->Release();
        std::ofstream out(fs::path(g_out) / file, std::ios::binary);
        out << "P6\n" << d.Width << " " << d.Height << "\n255\n";
        out.write(reinterpret_cast<const char*>(pixels.data()), static_cast<std::streamsize>(pixels.size()));
        return pixels;
    }
};

static void TestOverlay()
{
    WNDCLASSA type{};
    type.lpfnWndProc = &GameProc;
    type.hInstance = GetModuleHandleA(nullptr);
    type.lpszClassName = "FakeGame";
    RegisterClassA(&type);
    Screen s;
    s.window = CreateWindowExA(0, "FakeGame", "Fake game", WS_POPUP | WS_VISIBLE, 0, 0, 1280, 720, nullptr, nullptr, type.hInstance, nullptr);
    DXGI_SWAP_CHAIN_DESC d{};
    d.BufferCount = 1;
    d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.BufferDesc.Width = 1280;
    d.BufferDesc.Height = 720;
    d.BufferUsage = 0x430;                     // as the game asks for it
    d.OutputWindow = s.window;
    d.SampleDesc.Count = 1;
    d.Windowed = TRUE;
    d.SwapEffect = DXGI_SWAP_EFFECT_SEQUENTIAL;   // keeps the picture, so the test can look at it
    d.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    const HRESULT made = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d,
                                                       &s.chain, &s.device, nullptr, &s.context);
    CHECK(SUCCEEDED(made));
    if (FAILED(made))
        return;
    RAWINPUTDEVICE raw[] = { { 1, 6, 0, s.window }, { 1, 2, 0, s.window } };
    RegisterRawInputDevices(raw, 2, sizeof raw[0]);

    static PreviewLink link(g_data);
    static Inspector* inspector;
    static volatile bool fail = false;
    overlay::Options options;
    options.style = &Inspector::ApplyStyle;
    options.draw = [](bool& open, uint64_t frame, double seconds) {
        if (!inspector)
            inspector = new Inspector(link);
        ++link.tick;
        if (fail)
            *reinterpret_cast<volatile int*>(8) = 1;
        inspector->Draw(open, frame, seconds);
    };
    CHECK(overlay::Attach(s.chain, s.window, options));
    CHECK(!overlay::Attach(s.chain, s.window, options));

    s.Frame();
    const auto closed = s.Capture("closed.ppm");
    CHECK(PartMatching(closed, Dark) == 0);
    SetForegroundWindow(s.window);
    SendMouse(MOUSEEVENTF_MOVE, 3, 3);
    SendKey('G', true), SendKey('G', false);
    for (int i = 0; i < 10; ++i)
        s.Frame(), Sleep(5);
    const bool realInput = g_gameRaw >= 3 && g_gameChars == 1;
    std::printf("  real mouse and keyboard input available: %s\n", realInput ? "yes" : "no");
    CHECK(inspector == nullptr);
    SendMessageA(s.window, WM_KEYDOWN, VK_F7, 1);
    CHECK(overlay::IsOpen());
    SendMessageA(s.window, WM_KEYDOWN, VK_F7, 1 | 1 << 30);   // held down: must not flicker
    CHECK(overlay::IsOpen());
    for (int i = 0; i < 600 && (!inspector || !inspector->Ready()); ++i) {
        s.Frame();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(inspector && inspector->Ready());
    inspector->SelectSetting("iPreloadSizeLimit");
    for (int i = 0; i < 5; ++i)
        s.Frame();
    const auto shown = s.Capture("overlay.ppm");
    std::printf("  window covers %.0f%%, text %.2f%%, brightest %d, font %s %.0f px\n", PartMatching(shown, Dark) * 100, PartMatching(shown, Bright) * 100,
                *std::max_element(shown.begin(), shown.end()), ImGui::GetFont()->GetDebugName(), ImGui::GetFontSize());
    CHECK(PartMatching(shown, Dark) > 0.45);
    CHECK(PartMatching(shown, Bright) > 0.003);

    g_gameChars = 0;
    SendMessageA(s.window, WM_CHAR, 'x', 1);
    CHECK_EQUAL(g_gameChars, 0);               // the game must not hear typing while the window is open

    if (realInput) {
        const auto settle = [&s] { for (int i = 0; i < 10; ++i) s.Frame(), Sleep(5); };
        g_gameRaw = g_gameChars = 0;
        const ImVec2 before = ImGui::GetIO().MousePos;
        SendMouse(MOUSEEVENTF_MOVE, 40, 25);
        settle();
        const ImVec2 after = ImGui::GetIO().MousePos;
        std::printf("  pointer moved by %.0f, %.0f\n", after.x - before.x, after.y - before.y);
        CHECK(after.x > before.x && after.y > before.y);
        CHECK_EQUAL(g_gameRaw, 0);
        SendMouse(MOUSEEVENTF_LEFTDOWN, 0, 0);
        settle();
        CHECK(ImGui::GetIO().MouseDown[0]);
        CHECK_EQUAL(g_gameRaw, 0);
        SendMouse(MOUSEEVENTF_LEFTUP, 0, 0);
        settle();
        CHECK(!ImGui::GetIO().MouseDown[0]);
        CHECK_EQUAL(g_gameRaw, 1);             // the game does hear about releases
        SendKey('G', true);
        settle();
        CHECK_EQUAL(g_gameRaw, 1);
        SendKey('G', false);
        settle();
        CHECK_EQUAL(g_gameRaw, 2);
        CHECK_EQUAL(g_gameChars, 0);
    }

    CHECK(SUCCEEDED(s.chain->ResizeBuffers(1, 1920, 1080, DXGI_FORMAT_UNKNOWN, DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH)));   // nothing may hold on to the old picture
    for (int i = 0; i < 3; ++i)
        s.Frame();
    const auto large = s.Capture("overlay_1080.ppm");
    CHECK(PartMatching(large, Dark) > 0.2);
    // The heading "INI checker" and the rest of the tab row: a text-shaped amount of light, not a block and not nothing.
    std::printf("  after resizing: window %.0f%%, text %.2f%%\n", PartMatching(large, Dark) * 100, PartMatching(large, Bright) * 100);

    SendMessageA(s.window, WM_KEYDOWN, VK_F7, 1);
    CHECK(!overlay::IsOpen());
    g_gameChars = 0;
    SendMessageA(s.window, WM_CHAR, 'x', 1);
    CHECK_EQUAL(g_gameChars, 1);
    s.Frame();

    // An error inside the window: the game must carry on without it.
    fail = true;
    SendMessageA(s.window, WM_KEYDOWN, VK_F7, 1);
    CHECK(overlay::IsOpen());
    s.Frame();
    CHECK(!overlay::IsOpen());
    SendMessageA(s.window, WM_KEYDOWN, VK_F7, 1);
    CHECK(!overlay::IsOpen());
    s.Frame();
    s.Frame();
}

// ---- The plugin file ------------------------------------------------------------------------------------------------

static void TestPluginFile()
{
    const HMODULE plugin = LoadLibraryA(fs::absolute(g_plugin).string().c_str());
    CHECK(plugin != nullptr);
    if (!plugin)
        return;
    const auto query = reinterpret_cast<bool (*)(const F4SEInterface*, PluginInfo*)>(GetProcAddress(plugin, "F4SEPlugin_Query"));
    const auto load = reinterpret_cast<bool (*)(const F4SEInterface*)>(GetProcAddress(plugin, "F4SEPlugin_Load"));
    CHECK(query && load);
    if (!query || !load)
        return;
    F4SEInterface f4se{};
    f4se.QueryInterface = [](uint32_t) -> void* { return nullptr; };
    f4se.GetPluginHandle = []() -> uint32_t { return 1; };
    PluginInfo info{};
    f4se.runtimeVersion = kRuntime_1_10_163;
    CHECK(query(&f4se, &info));
    CHECK_EQUAL(std::string(info.name), "EngineInspector");
    f4se.runtimeVersion = 0x010A3D80;          // 1.10.984
    CHECK(!query(&f4se, &info));
    f4se.runtimeVersion = kRuntime_1_10_163;
    CHECK(!load(&f4se));                       // no messages from F4SE: nothing to do

    static void (*handler)(F4SEMessage*) = nullptr;
    static F4SEMessagingInterface messaging{};
    messaging.RegisterListener = [](uint32_t, const char*, void (*h)(F4SEMessage*)) { handler = h; return true; };
    f4se.QueryInterface = [](uint32_t id) -> void* { return id == kF4SEMessaging ? &messaging : nullptr; };
    CHECK(load(&f4se));
    CHECK(handler != nullptr);
    F4SEMessage message{ "F4SE", kMessageInputLoaded, 0, nullptr };
    handler(&message);                         // this test isn't Fallout 4, and the plugin must notice
    message.type = kMessageGameLoaded;
    handler(&message);
    char documents[MAX_PATH];
    SHGetFolderPathA(nullptr, CSIDL_MYDOCUMENTS, nullptr, SHGFP_TYPE_CURRENT, documents);
    std::ifstream log(fs::path(documents) / "My Games" / "Fallout4" / "F4SE" / "EngineInspector.log");
    const std::string text((std::istreambuf_iterator<char>(log)), {});
    CHECK(text.find("so it stays off") != std::string::npos);
}

// ---- Timing the engine ----------------------------------------------------------------------------------------------

static uint8_t* g_engine;                      // memory laid out like the exe, with our own functions in it

template <class Result, class... Args>
static Result Engine(int stage, Args... args)
{
    return reinterpret_cast<Result (*)(Args...)>(g_engine + kStages[static_cast<size_t>(stage)].offset)(args...);
}

static void Busy(double ms)
{
    LARGE_INTEGER unit, start, now;
    QueryPerformanceFrequency(&unit);
    QueryPerformanceCounter(&start);
    do
        QueryPerformanceCounter(&now);
    while (static_cast<double>(now.QuadPart - start.QuadPart) * 1000 < ms * static_cast<double>(unit.QuadPart));
}

static void PutJump(int stage, void* to)
{
    uint8_t* at = g_engine + kStages[static_cast<size_t>(stage)].offset;
    std::memset(at, 0x90, kStages[static_cast<size_t>(stage)].size);
    const uint8_t code[] = { 0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xE0 };    // mov rax, to; jmp rax
    std::memcpy(at, code, sizeof code);
    std::memcpy(at + 2, &to, 8);
}

static bool g_hitch, g_throw;
static int g_enginePieces;

static void EngineFrame(void*)
{
    Busy(1);
    CHECK_EQUAL(Engine<uint64_t>(StScripts, uint64_t(1), uint64_t(2), uint64_t(3), uint64_t(4)), 0x1234567890ABCDEFull);
    CHECK_EQUAL((Engine<float>(StPhysics, 1.5f, 2.5f)), 4.f);
    std::thread other([] { Engine<void>(StActor, g_hitch ? 30 : 1); });
    other.join();
    if (g_throw) {
        bool caught = false;
        try {
            Engine<void>(StPlayer, 1);
        } catch (const std::exception& e) {        // has to find its way through two wrappers
            caught = std::string(e.what()) == "from the engine";
        }
        CHECK(caught);
    }
    // Twelve arguments, eight of them on the stack.
    CHECK_EQUAL((Engine<uint64_t>(StTasks, uint64_t(1), 2.0, uint64_t(3), uint64_t(4), uint64_t(5), 6.0, uint64_t(7), uint64_t(8), uint64_t(9), uint64_t(10), uint64_t(11), uint64_t(12))), 123456789101112ull);
    Engine<void>(StDraw);
}

static uint64_t ManyArguments(uint64_t a, double b, uint64_t c, uint64_t d, uint64_t e, double f, uint64_t g, uint64_t h, uint64_t i, uint64_t j, uint64_t k, uint64_t l)
{
    return a == 1 && b == 2 && c == 3 && d == 4 && e == 5 && f == 6 && g == 7 && h == 8 && i == 9 && j == 10 && k == 11 && l == 12 ? 123456789101112ull : 0;
}

static void TestFrameTimer()
{
    constexpr size_t size = 0x2A00000;
    g_engine = static_cast<uint8_t*>(VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    CHECK(g_engine != nullptr);
    if (!g_engine)
        return;
    for (int i = 0; i < StHooked; ++i)
        PutJump(i, reinterpret_cast<void*>(+[] { ++g_enginePieces; }));
    PutJump(StFrame, reinterpret_cast<void*>(&EngineFrame));
    PutJump(StTasks, reinterpret_cast<void*>(&ManyArguments));
    PutJump(StScripts, reinterpret_cast<void*>(+[](uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
        CHECK(a == 1 && b == 2 && c == 3 && d == 4);
        Busy(3);
        return uint64_t(0x1234567890ABCDEF);
    }));
    PutJump(StPhysics, reinterpret_cast<void*>(+[](float a, float b) { return a + b; }));
    PutJump(StActor, reinterpret_cast<void*>(+[](int ms) { Busy(ms); }));
    PutJump(StPlayer, reinterpret_cast<void*>(+[](int) { Engine<void>(StCombat, 1); }));
    PutJump(StCombat, reinterpret_cast<void*>(+[](int) { throw std::runtime_error("from the engine"); }));
    PutJump(StDraw, reinterpret_cast<void*>(+[] {
        Busy(1);
        int64_t slot;
        frame_timer::PresentBegins(slot);
        Busy(2);
        frame_timer::PresentEnds(slot);
    }));
    // A function that changes nothing but rax, and a caller that counts on that, as optimised game code can.
    const uint8_t quiet[] = { 0xB8, 7, 0, 0, 0, 0xC3 };
    std::memcpy(g_engine + kStages[StPlants].offset, quiet, sizeof quiet);
    uint8_t* caller = g_engine + size - 256;
    const uint8_t code[] = {
        0x48, 0x83, 0xEC, 0x28,                    // sub rsp, 28h
        0x49, 0xBA, 1, 2, 3, 4, 5, 6, 7, 8,        // mov r10, ...
        0x49, 0xBB, 9, 8, 7, 6, 5, 4, 3, 2,        // mov r11, ...
        0x66, 0x49, 0x0F, 0x6E, 0xDA,              // movq xmm3, r10
        0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0,        // mov rax, function
        0xFF, 0xD0,                                // call rax
        0x66, 0x48, 0x0F, 0x7E, 0xD8,              // movq rax, xmm3
        0x4C, 0x29, 0xD0,                          // sub rax, r10
        0x4C, 0x01, 0xD8,                          // add rax, r11
        0x48, 0x83, 0xC4, 0x28, 0xC3 };
    std::memcpy(caller, code, sizeof code);
    const uint64_t plants = reinterpret_cast<uint64_t>(g_engine + kStages[StPlants].offset);
    std::memcpy(caller + 31, &plants, 8);
    const auto registers = reinterpret_cast<uint64_t (*)()>(caller);
    CHECK_EQUAL(registers(), 0x0203040506070809ull);

    static CallCounters hooks;
    const uint64_t frameAddress = reinterpret_cast<uint64_t>(g_engine) + kStages[StFrame].offset;
    std::string error;
    CHECK(hooks.Start(frameAddress, kStages[StFrame].size, error));   // counted before it is timed
    std::string saved;
    const auto setup = [&] {
        frame_timer::Setup s;
        s.base = reinterpret_cast<uint64_t>(g_engine);
        s.mainThread = GetCurrentThreadId();
        s.place = [] { return Place{ true, true, 0x77, 1, 2, 3 }; };
        s.allowed = [](uint32_t offset) { return offset != kStages[StGarbage].offset; };    // as if the list were wrong about one
        s.save = [&saved](const PerfRecording& r) { saved = r.Report(); };
        return s;
    };
    for (int round = 0; round < 2; ++round) {      // it can be used again
        CHECK(frame_timer::Start(hooks, setup(), "round " + std::to_string(round), error));
        CHECK(frame_timer::Running());
        for (int i = 0; i < 80; ++i) {
            g_hitch = i == 60;
            g_throw = i % 10 == 5;
            Engine<void>(StFrame, nullptr);
        }
        CHECK_EQUAL(registers(), 0x0203040506070809ull);
        frame_timer::Stop(hooks);
        CHECK(!frame_timer::Running());
        const PerfRecording r = frame_timer::Result();
        for (const std::string& note : r.notes)
            std::printf("  %s\n", note.c_str());
        CHECK_EQUAL(r.timers, static_cast<int>(StHooked) - 1);
        CHECK_EQUAL(r.wanted, static_cast<int>(StHooked));
        CHECK(saved.find("NiObjectGarbage::Update]. The game has no function that starts there.") != std::string::npos);
        CHECK_EQUAL(r.Calls(StTasks), 79u);
        CHECK_EQUAL(r.Seen(), 79u);
        CHECK_EQUAL(r.Calls(StScripts), 79u);
        CHECK_EQUAL(r.Calls(StActor), 79u);
        const StageCost scripts = r.Average(StScripts), actors = r.Average(StActor), present = r.Average(StPresent), draw = r.Average(StDraw), rest = r.Average(StFrame);
        std::printf("  average ms: scripts %.2f, actors %.2f elsewhere, present %.2f, drawing %.2f, rest %.2f\n", scripts.ms, actors.elsewhere, present.ms, draw.ms, rest.ms);
        CHECK(scripts.ms >= 2.9f && scripts.ms < 6);
        CHECK(actors.ms == 0 && actors.elsewhere >= 0.9f);
        CHECK(present.ms >= 1.9f && present.ms < 4);
        CHECK(draw.ms >= 0.9f && draw.ms < 2.9f);  // without the 2 ms inside it
        const auto worst = std::max_element(r.Stutters().begin(), r.Stutters().end(), [](const Stutter& a, const Stutter& b) { return a.frame.ms < b.frame.ms; });
        CHECK(worst != r.Stutters().end());
        if (worst != r.Stutters().end()) {
            CHECK_EQUAL(worst->cause, static_cast<int>(StActor));
            CHECK(worst->elsewhere && worst->place.interior && worst->place.cell == 0x77);
        }
        CHECK(saved.find("round " + std::to_string(round)) != std::string::npos);
        CHECK(saved.find("NPC updates (other thread)") != std::string::npos);
    }
    uint64_t calls = 0, from = 0;
    CHECK(hooks.Sample(frameAddress, calls, from));
    CHECK_EQUAL(calls, 160u);                      // the counter went on through it all
    Engine<void>(StFrame, nullptr);
    CHECK(hooks.Sample(frameAddress, calls, from) && calls == 161);
    hooks.Stop(frameAddress);
    CHECK(g_engine[kStages[StFrame].offset] == 0x48);     // and every function is back to what it was
    CHECK(g_engine[kStages[StScripts].offset] == 0x48);

    // A mod got there first with something that can't be moved: the rest still works.
    const uint8_t loop[] = { 0xFF, 0xC1, 0xFF, 0xC9, 0x90, 0x90, 0x75, 0xFA, 0xC3 };
    PutJump(StStory, reinterpret_cast<void*>(+[] {}));
    static CallCounters fresh;
    std::memcpy(g_engine + kStages[StStory].offset, loop, sizeof loop);
    void* original = nullptr;
    CHECK(!fresh.Wrap(reinterpret_cast<uint64_t>(g_engine) + kStages[StStory].offset, 197, caller, &original, error));
    CHECK(!error.empty());
}

int main(int argc, char** argv)
{
    if (argc != 4)
        return 2;
    setvbuf(stdout, nullptr, _IONBF, 0);
    g_data = argv[1];
    g_plugin = argv[2];
    g_out = argv[3];
    fs::create_directories(g_out);
    const struct { const char* name; void (*run)(); } tests[] = {
        { "INI rules", TestAgainstWindows }, { "game memory", TestGameMemory }, { "call counters", TestCounters },
        { "frame timer", TestFrameTimer }, { "patch scan", TestPatchScan }, { "plugin file", TestPluginFile }, { "window", TestOverlay },
    };
    for (const auto& t : tests) {
        std::printf("%s\n", t.name);
        t.run();
    }
    return Finish();
}
