#include "../ui/inspector.h"
#include "f4se.h"
#include "fallout4.h"
#include "frame_timer.h"
#include "log.h"
#include "overlay.h"

#include <shlobj.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string>

using namespace fo4;

static uint32_t g_handle;
static Fallout4* g_game;
static Inspector* g_inspector;     // made the first time the window opens, so the game starts no slower

static int ReadKey(const std::string& ini, const char* name, const char* normal, std::string* shown = nullptr)
{
    char text[32] = {};
    GetPrivateProfileStringA("Main", name, normal, text, sizeof text, ini.c_str());
    if (shown)
        *shown = Trim(text);
    const std::string key = Lower(Trim(text));
    const struct { const char* name; int code; } names[] = {
        { "insert", VK_INSERT }, { "delete", VK_DELETE }, { "home", VK_HOME }, { "end", VK_END }, { "pageup", VK_PRIOR },
        { "pagedown", VK_NEXT }, { "pause", VK_PAUSE }, { "scrolllock", VK_SCROLL },
    };
    for (const auto& n : names)
        if (key == n.name)
            return n.code;
    if (key.size() > 1 && key[0] == 'f')
        if (const int n = std::atoi(key.c_str() + 1); n >= 1 && n <= 24)
            return VK_F1 + n - 1;
    if (key.starts_with("0x"))
        if (const long code = std::strtol(key.c_str(), nullptr, 16); code > 0 && code < 256)
            return static_cast<int>(code);
    Log(std::string(name) + " \"" + key + "\" isn't known. Using " + normal + ".");
    if (shown)
        *shown = normal;
    return VK_F1 + std::atoi(normal + 1) - 1;
}

// ---- The record key, and the line on the screen that goes with it ----
static std::string g_recordKey, g_toggleKey;
static std::mutex g_noticeLock;
static std::string g_notice;
static uint64_t g_noticeUntil;

static void Notice(const std::string& text)
{
    std::scoped_lock hold(g_noticeLock);
    g_notice = text;
    g_noticeUntil = GetTickCount64() + 8000;
}

static void ToggleRecording()
{
    if (g_game->SpeedTesting()) {
        g_game->StopRecording();
        Notice("Speed test stopped. The setting has its old value again.");
        return;
    }
    if (g_game->Recording()) {
        g_game->StopRecording();
        const PerfRecording done = g_game->LastRecording();
        Notice("Recording stopped, " + std::to_string(done.StutterCount()) + " stutters. " + g_toggleKey + ", Performance shows the result.");
        return;
    }
    std::string error;
    if (!g_game->StartRecording(true, error))
        Notice(error.empty() ? "Recording could not start." : error);
}

static std::string Banner()
{
    if (g_game->SpeedTesting()) {
        if (const std::string line = g_game->SpeedTestLine(); !line.empty())
            return line;
        if (const auto tests = g_game->SpeedTests(); !tests.empty())
            Notice("Speed test done. " + g_toggleKey + ", Performance shows the result.");
    }
    if (g_game->Recording()) {
        const auto now = frame_timer::Now();
        char text[128];
        std::snprintf(text, sizeof text, "REC %d:%02d   stutters: %d   %s stops", static_cast<int>(now.seconds) / 60, static_cast<int>(now.seconds) % 60,
                      now.stutters, g_recordKey.c_str());
        return text;
    }
    std::scoped_lock hold(g_noticeLock);
    return GetTickCount64() < g_noticeUntil ? g_notice : std::string();
}

static void OpenLogIn(std::string folder)
{
    char documents[MAX_PATH];
    if (folder.empty() && SUCCEEDED(SHGetFolderPathA(nullptr, CSIDL_MYDOCUMENTS, nullptr, SHGFP_TYPE_CURRENT, documents)))
        folder = std::string(documents) + "\\My Games\\Fallout4\\";
    std::error_code error;
    std::filesystem::create_directories(folder + "F4SE", error);
    OpenLog(folder + "F4SE\\EngineInspector.log");
}

static void OnMessage(F4SEMessage* message)
{
    if (!message || (message->type != kMessageInputLoaded && message->type != kMessageGameLoaded))
        return;
    // The second message comes from a loading thread.
    static std::mutex lock;
    std::scoped_lock hold(lock);
    static bool done = false;
    if (done)
        return;
    // Not while loading: F4SE 0.6.23 loads plugins before the game has created its settings.
    const bool recognised = g_game->Recognised();
    OpenLogIn(recognised ? g_game->UserFolder() : std::string());
    if (!recognised) {
        Log("This Fallout4.exe isn't the 1.10.163 this plugin knows, so it stays off.");
        done = true;
        return;
    }
    g_game->CheckCode();
    IDXGISwapChain* chain = g_game->SwapChain();
    if (!chain || !g_game->Window()) {
        Log("The game's window isn't there yet. Trying again later.");
        return;
    }
    const std::string ini = PluginFolder() + "EngineInspector.ini";
    overlay::Options options;
    options.toggleKey = ReadKey(ini, "ToggleKey", "F7", &g_toggleKey);
    options.recordKey = ReadKey(ini, "RecordKey", "F8", &g_recordKey);
    options.record = &ToggleRecording;
    options.closing = [] { g_game->StopRecording(); };
    options.banner = &Banner;
    options.drawBanner = &Inspector::DrawBanner;
    options.fontSize = static_cast<float>(GetPrivateProfileIntA("Main", "FontSize", 0, ini.c_str()));
    options.style = &Inspector::ApplyStyle;
    options.draw = [](bool& open, uint64_t frame, double seconds) {
        if (!g_inspector)
            g_inspector = new Inspector(*g_game);
        g_inspector->Draw(open, frame, seconds);
    };
    done = true;
    g_game->TimersInUse();
    Log(overlay::Attach(chain, g_game->Window(), std::move(options)) ? "Ready. Press the key set in EngineInspector.ini (F7 unless changed)." : "Could not attach to the game's window.");
}

extern "C" __declspec(dllexport) bool F4SEPlugin_Query(const F4SEInterface* f4se, PluginInfo* info)
{
    info->infoVersion = 1;
    info->name = "EngineInspector";
    info->version = 4;
    return !f4se->isEditor && f4se->runtimeVersion == kRuntime_1_10_163;
}

extern "C" __declspec(dllexport) bool F4SEPlugin_Load(const F4SEInterface* f4se)
{
    g_handle = f4se->GetPluginHandle();
    g_game = new Fallout4;         // kept until the process ends, like the hooks that use it
    auto* messaging = static_cast<F4SEMessagingInterface*>(f4se->QueryInterface(kF4SEMessaging));
    if (!messaging || !messaging->RegisterListener(g_handle, "F4SE", &OnMessage)) {
        Log("F4SE's messages aren't available.");
        OpenLogIn({});
        return false;
    }
    Log("Engine Inspector " INSPECTOR_VERSION ", F4SE 0." + std::to_string(f4se->f4seVersion >> 16 & 255) + "." + std::to_string(f4se->f4seVersion >> 4 & 4095) + ", loaded from " + PluginFolder());
    return true;
}
