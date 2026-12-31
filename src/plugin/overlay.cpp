#include "overlay.h"

#include "frame_timer.h"
#include "log.h"
#include "memory.h"

#include <d3d11.h>
#include <imgui.h>
#include <imgui_impl_dx11.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <mutex>

namespace fo4::overlay {

namespace {

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);

Options g_options;
PresentFn g_present;
WNDPROC g_windowProc;
HWND g_window;
std::recursive_mutex g_lock;       // the game presents from another thread on loading screens
std::atomic<bool> g_open, g_broken, g_away, g_noSync;
std::atomic<int> g_interval{ -1 };
std::atomic<uint64_t> g_frame;
ID3D11Device* g_device;
ID3D11DeviceContext* g_context;
ImVec2 g_mouse, g_screen;
int64_t g_lastTime, g_startTime, g_timeUnit;

int64_t Now()
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

// Clicks still go to whatever is under the real, hidden cursor: another window, a second screen, or the game's own
// close button. So it has to stay in the middle of the game while this window is open.
bool g_holding;

void HoldCursor(bool hold)
{
    RECT area;
    if (hold && GetForegroundWindow() == g_window && GetClientRect(g_window, &area)) {
        POINT corner{ area.right / 4, area.bottom / 4 }, size{ area.right / 2, area.bottom / 2 };
        ClientToScreen(g_window, &corner);
        const RECT middle{ corner.x, corner.y, corner.x + std::max(size.x, 1l), corner.y + std::max(size.y, 1l) };
        ClipCursor(&middle);
        g_holding = true;
    } else if (g_holding) {
        ClipCursor(nullptr);       // the game sets its own limits again by itself
        g_holding = false;
    }
}

void LoadFont(float height)
{
    ImGuiIO& io = ImGui::GetIO();
    const float size = g_options.fontSize > 0 ? g_options.fontSize : std::clamp(height / 1080 * 19, 14.f, 44.f);
    char folder[MAX_PATH] = {};
    GetWindowsDirectoryA(folder, MAX_PATH);
    const std::string font = std::string(folder) + "\\Fonts\\segoeui.ttf";
    std::error_code error;
    if (std::filesystem::exists(font, error))
        io.Fonts->AddFontFromFileTTF(font.c_str(), size);
    if (io.Fonts->Fonts.empty())
        io.Fonts->AddFontDefault();
    if (g_options.style)
        g_options.style(size / 18);
    Log("Drawing at " + std::to_string(static_cast<int>(height)) + " lines, text size " + std::to_string(static_cast<int>(size + 0.5f)) + ".");
}

bool Start(IDXGISwapChain* swapChain, float height)
{
    ID3D11Device* device = nullptr;
    if (FAILED(swapChain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&device)))) {
        Log("The screen isn't drawn with Direct3D 11, so the window can't be shown.");
        return false;
    }
    if (device == g_device) {
        device->Release();
        return true;
    }
    if (g_device) {                // the game made a new device
        ImGui_ImplDX11_Shutdown();
        g_context->Release();
        g_device->Release();
    }
    g_device = device;
    g_device->GetImmediateContext(&g_context);
    if (!ImGui::GetCurrentContext()) {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.BackendPlatformName = "Fallout 4";
        LoadFont(height);
    }
    return ImGui_ImplDX11_Init(g_device, g_context);
}

// Draws the window, or only a line of text when there is one.
void Render(IDXGISwapChain* swapChain, const std::string& banner)
{
    ID3D11Texture2D* target = nullptr;
    if (FAILED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&target)))) {
        Log("The game's picture can't be reached, so the window can't be shown.");
        g_broken = true;
        return;
    }
    D3D11_TEXTURE2D_DESC desc;
    target->GetDesc(&desc);
    ID3D11RenderTargetView* view = nullptr;
    if (!Start(swapChain, static_cast<float>(desc.Height)) || FAILED(g_device->CreateRenderTargetView(target, nullptr, &view))) {
        target->Release();
        g_broken = true;
        return;
    }

    if (banner.empty())
        HoldCursor(true);
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 screen(static_cast<float>(desc.Width), static_cast<float>(desc.Height));
    if (g_screen.x != screen.x || g_screen.y != screen.y) {
        g_screen = screen;
        g_mouse = { screen.x / 2, screen.y / 2 };
        io.AddMousePosEvent(g_mouse.x, g_mouse.y);
    }
    io.DisplaySize = screen;
    io.MouseDrawCursor = banner.empty();
    const int64_t now = Now();
    io.DeltaTime = std::clamp(static_cast<float>(static_cast<double>(now - g_lastTime) / static_cast<double>(g_timeUnit)), 0.0001f, 0.25f);
    g_lastTime = now;

    ImGui_ImplDX11_NewFrame();
    ImGui::NewFrame();
    bool open = true;
    if (banner.empty())
        g_options.draw(open, g_frame, static_cast<double>(now - g_startTime) / static_cast<double>(g_timeUnit));
    else
        g_options.drawBanner(banner);
    ImGui::Render();

    ID3D11RenderTargetView* oldTargets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11DepthStencilView* oldDepth = nullptr;
    g_context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, oldTargets, &oldDepth);
    g_context->OMSetRenderTargets(1, &view, nullptr);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    g_context->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, oldTargets, oldDepth);
    for (ID3D11RenderTargetView* old : oldTargets)
        if (old)
            old->Release();
    if (oldDepth)
        oldDepth->Release();
    view->Release();
    target->Release();
    if (!open) {
        g_open = false;
        HoldCursor(false);
    }
}

int Describe(EXCEPTION_POINTERS* error)
{
    const auto where = reinterpret_cast<uint64_t>(error->ExceptionRecord->ExceptionAddress);
    HMODULE module = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<const char*>(where), &module);
    char text[160];
    std::snprintf(text, sizeof text, "Error %08lX in %s at offset 0x%llX. The window is off until the game restarts.",
                  error->ExceptionRecord->ExceptionCode, ModuleAt(where).c_str(), static_cast<unsigned long long>(where - reinterpret_cast<uint64_t>(module)));
    Log(text);
    return EXCEPTION_EXECUTE_HANDLER;
}

// A mistake in this window must not take the game down with it.
void RenderSafely(IDXGISwapChain* swapChain, const std::string& banner)
{
    __try {
        Render(swapChain, banner);
    } __except (Describe(GetExceptionInformation())) {
        g_broken = true;
        g_open = false;
        HoldCursor(false);
    }
}

HRESULT STDMETHODCALLTYPE Present(IDXGISwapChain* swapChain, UINT interval, UINT flags)
{
    if (!(flags & DXGI_PRESENT_TEST)) {
        ++g_frame;
        if (g_open && !g_broken) {
            std::scoped_lock hold(g_lock);
            RenderSafely(swapChain, {});
        } else if (!g_broken && g_options.banner) {
            if (const std::string banner = g_options.banner(); !banner.empty()) {
                std::scoped_lock hold(g_lock);
                RenderSafely(swapChain, banner);
            }
        }
        g_interval = static_cast<int>(interval);
        if (g_noSync)
            interval = 0;
        int64_t slot;
        frame_timer::PresentBegins(slot);
        const HRESULT result = g_present(swapChain, interval, flags);
        frame_timer::PresentEnds(slot);
        return result;
    }
    return g_present(swapChain, interval, flags);
}

ImGuiKey KeyOf(WPARAM key)
{
    if (key >= 'A' && key <= 'Z')
        return static_cast<ImGuiKey>(ImGuiKey_A + (key - 'A'));
    if (key >= '0' && key <= '9')
        return static_cast<ImGuiKey>(ImGuiKey_0 + (key - '0'));
    switch (key) {
    case VK_TAB: return ImGuiKey_Tab;
    case VK_LEFT: return ImGuiKey_LeftArrow;
    case VK_RIGHT: return ImGuiKey_RightArrow;
    case VK_UP: return ImGuiKey_UpArrow;
    case VK_DOWN: return ImGuiKey_DownArrow;
    case VK_PRIOR: return ImGuiKey_PageUp;
    case VK_NEXT: return ImGuiKey_PageDown;
    case VK_HOME: return ImGuiKey_Home;
    case VK_END: return ImGuiKey_End;
    case VK_DELETE: return ImGuiKey_Delete;
    case VK_BACK: return ImGuiKey_Backspace;
    case VK_SPACE: return ImGuiKey_Space;
    case VK_RETURN: return ImGuiKey_Enter;
    case VK_ESCAPE: return ImGuiKey_Escape;
    default: return ImGuiKey_None;
    }
}

void Modifiers()
{
    ImGuiIO& io = ImGui::GetIO();
    io.AddKeyEvent(ImGuiMod_Ctrl, GetKeyState(VK_CONTROL) < 0);
    io.AddKeyEvent(ImGuiMod_Shift, GetKeyState(VK_SHIFT) < 0);
    io.AddKeyEvent(ImGuiMod_Alt, GetKeyState(VK_MENU) < 0);
}

// The game locks the Windows cursor to the middle of the screen while playing, so the pointer follows the mouse's own
// movement instead. Returns true when the game should get the message as well: it must see keys and buttons being
// let go, or it would think they are still held.
bool RawInput(LPARAM handle)
{
    RAWINPUT input;
    UINT size = sizeof input;
    if (GetRawInputData(reinterpret_cast<HRAWINPUT>(handle), RID_INPUT, &input, &size, sizeof(RAWINPUTHEADER)) == static_cast<UINT>(-1))
        return false;
    if (input.header.dwType == RIM_TYPEKEYBOARD)
        return (input.data.keyboard.Flags & RI_KEY_BREAK) != 0;
    if (input.header.dwType != RIM_TYPEMOUSE)
        return false;
    ImGuiIO& io = ImGui::GetIO();
    const RAWMOUSE& mouse = input.data.mouse;
    if (mouse.usFlags & MOUSE_MOVE_ABSOLUTE) {
        POINT p;
        RECT client;
        if (GetCursorPos(&p) && ScreenToClient(g_window, &p) && GetClientRect(g_window, &client) && client.right && client.bottom)
            g_mouse = { static_cast<float>(p.x) * g_screen.x / static_cast<float>(client.right),
                        static_cast<float>(p.y) * g_screen.y / static_cast<float>(client.bottom) };
    } else {
        const float speed = std::max(1.f, g_screen.y / 1080);
        g_mouse.x += static_cast<float>(mouse.lLastX) * speed;
        g_mouse.y += static_cast<float>(mouse.lLastY) * speed;
    }
    g_mouse.x = std::clamp(g_mouse.x, 0.f, std::max(0.f, g_screen.x - 1));
    g_mouse.y = std::clamp(g_mouse.y, 0.f, std::max(0.f, g_screen.y - 1));
    io.AddMousePosEvent(g_mouse.x, g_mouse.y);
    const USHORT b = mouse.usButtonFlags;
    const struct { USHORT down, up; int button; } buttons[] = {
        { RI_MOUSE_LEFT_BUTTON_DOWN, RI_MOUSE_LEFT_BUTTON_UP, 0 },
        { RI_MOUSE_RIGHT_BUTTON_DOWN, RI_MOUSE_RIGHT_BUTTON_UP, 1 },
        { RI_MOUSE_MIDDLE_BUTTON_DOWN, RI_MOUSE_MIDDLE_BUTTON_UP, 2 },
    };
    bool pressed = (b & (RI_MOUSE_BUTTON_4_DOWN | RI_MOUSE_BUTTON_5_DOWN | RI_MOUSE_WHEEL)) != 0;
    bool released = (b & (RI_MOUSE_BUTTON_4_UP | RI_MOUSE_BUTTON_5_UP)) != 0;
    for (const auto& x : buttons) {
        if (b & x.down)
            io.AddMouseButtonEvent(x.button, true), pressed = true;
        if (b & x.up)
            io.AddMouseButtonEvent(x.button, false), released = true;
    }
    if (b & RI_MOUSE_WHEEL)
        io.AddMouseWheelEvent(0, static_cast<float>(static_cast<short>(mouse.usButtonData)) / WHEEL_DELTA);
    return released && !pressed;
}

LRESULT Forward(HWND window, UINT message, WPARAM w, LPARAM l)
{
    return IsWindowUnicode(window) ? CallWindowProcW(g_windowProc, window, message, w, l)
                                   : CallWindowProcA(g_windowProc, window, message, w, l);
}

LRESULT Default(HWND window, UINT message, WPARAM w, LPARAM l)
{
    return IsWindowUnicode(window) ? DefWindowProcW(window, message, w, l) : DefWindowProcA(window, message, w, l);
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM w, LPARAM l)
{
    if ((message == WM_KEYDOWN || message == WM_SYSKEYDOWN) && static_cast<int>(w) == g_options.toggleKey) {
        if (!(l & (1 << 30))) {    // not a repeat
            std::scoped_lock hold(g_lock);
            g_open = !g_open && !g_broken;
            if (!g_open)
                HoldCursor(false);
            Log(g_open ? "Window opened." : g_broken ? "The window can't open because of an earlier error." : "Window closed.");
            if (ImGui::GetCurrentContext())
                ImGui::GetIO().ClearInputKeys(), ImGui::GetIO().ClearInputMouse();
        }
        return 0;
    }
    if (message == WM_KEYDOWN && static_cast<int>(w) == g_options.recordKey && g_options.record) {
        if (!(l & (1 << 30)))
            g_options.record();
        return 0;
    }
    if (message == WM_ACTIVATE && LOWORD(w) == WA_INACTIVE)
        g_away = true;
    if (message == WM_DESTROY && g_options.closing)
        g_options.closing();
    if (!g_open)
        return Forward(window, message, w, l);

    std::unique_lock hold(g_lock);
    if (!ImGui::GetCurrentContext()) {
        hold.unlock();
        return Forward(window, message, w, l);
    }
    ImGuiIO& io = ImGui::GetIO();
    switch (message) {
    case WM_INPUT: {
        const bool share = RawInput(l);
        hold.unlock();
        return share ? Forward(window, message, w, l) : Default(window, message, w, l);
    }
    case WM_MOUSEMOVE:
        return 0;
    case WM_KEYDOWN:
    case WM_KEYUP:
        Modifiers();
        if (const ImGuiKey key = KeyOf(w); key != ImGuiKey_None)
            io.AddKeyEvent(key, message == WM_KEYDOWN);
        return 0;
    case WM_CHAR: {
        wchar_t wide[2] = { static_cast<wchar_t>(w), 0 };
        if (!IsWindowUnicode(window)) {
            const char narrow = static_cast<char>(w);
            MultiByteToWideChar(CP_ACP, 0, &narrow, 1, wide, 1);
        }
        io.AddInputCharacterUTF16(static_cast<ImWchar16>(wide[0]));
        return 0;
    }
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE)
            io.ClearInputKeys(), io.ClearInputMouse(), HoldCursor(false);
        break;
    default:
        break;
    }
    hold.unlock();
    return Forward(window, message, w, l);
}

}  // namespace

bool Attach(IDXGISwapChain* swapChain, HWND window, Options options)
{
    if (g_present || !swapChain || !window || !options.draw)
        return false;
    g_options = std::move(options);
    g_window = window;
    LARGE_INTEGER unit;
    QueryPerformanceFrequency(&unit);
    g_timeUnit = unit.QuadPart;
    g_startTime = g_lastTime = Now();

    constexpr int kPresent = 8;    // IDXGISwapChain's table: IUnknown 3, IDXGIObject 4, IDXGIDeviceSubObject 1
    void** table = *reinterpret_cast<void***>(swapChain);
    DWORD old;
    if (!VirtualProtect(&table[kPresent], sizeof(void*), PAGE_EXECUTE_READWRITE, &old))
        return false;
    g_present = reinterpret_cast<PresentFn>(table[kPresent]);
    InterlockedExchangePointer(&table[kPresent], reinterpret_cast<void*>(&Present));
    VirtualProtect(&table[kPresent], sizeof(void*), old, &old);

    const auto proc = reinterpret_cast<LONG_PTR>(&WindowProc);
    g_windowProc = reinterpret_cast<WNDPROC>(IsWindowUnicode(window) ? GetWindowLongPtrW(window, GWLP_WNDPROC) : GetWindowLongPtrA(window, GWLP_WNDPROC));
    IsWindowUnicode(window) ? SetWindowLongPtrW(window, GWLP_WNDPROC, proc) : SetWindowLongPtrA(window, GWLP_WNDPROC, proc);
    return true;
}

bool IsOpen() { return g_open; }
bool WasAway() { return g_away.exchange(false); }
int Interval() { return g_interval; }
void NoSync(bool on) { g_noSync = on; }
bool SyncIgnored() { return g_noSync; }

}  // namespace fo4::overlay
