#include "../ui/inspector.h"
#include "f4se.h"
#include "fallout4.h"
#include "log.h"
#include "overlay.h"

#include <cstdlib>
#include <string>

using namespace fo4;

static uint32_t g_handle;
static Fallout4* g_game;
static Inspector* g_inspector;     // made the first time the window opens, so the game starts no slower

static int ReadKey(const std::string& ini)
{
    char text[32] = {};
    GetPrivateProfileStringA("Main", "ToggleKey", "F7", text, sizeof text, ini.c_str());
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
    Log("ToggleKey \"" + key + "\" isn't known. Using F7.");
    return VK_F7;
}

static void OnMessage(F4SEMessage* message)
{
    if (!message || (message->type != kMessageInputLoaded && message->type != kMessageGameLoaded))
        return;
    static bool done = false;
    if (done)
        return;
    // Not while loading: depending on F4SE's version, the game may not have created its settings by then.
    if (!g_game->Recognised()) {
        Log("This Fallout4.exe isn't the 1.10.163 this plugin knows, so it stays off.");
        done = true;
        return;
    }
    IDXGISwapChain* chain = g_game->SwapChain();
    if (!chain || !g_game->Window())
        return;                    // try again at the next message
    const std::string ini = PluginFolder() + "EngineInspector.ini";
    overlay::Options options;
    options.toggleKey = ReadKey(ini);
    options.fontSize = static_cast<float>(GetPrivateProfileIntA("Main", "FontSize", 0, ini.c_str()));
    options.style = &Inspector::ApplyStyle;
    options.draw = [](bool& open, uint64_t frame, double seconds) {
        if (!g_inspector)
            g_inspector = new Inspector(*g_game);
        g_inspector->Draw(open, frame, seconds);
    };
    done = true;
    Log(overlay::Attach(chain, g_game->Window(), std::move(options)) ? "Ready." : "Could not attach to the game's window.");
}

extern "C" __declspec(dllexport) bool F4SEPlugin_Query(const F4SEInterface* f4se, PluginInfo* info)
{
    info->infoVersion = 1;
    info->name = "EngineInspector";
    info->version = 1;
    return !f4se->isEditor && f4se->runtimeVersion == kRuntime_1_10_163;
}

extern "C" __declspec(dllexport) bool F4SEPlugin_Load(const F4SEInterface* f4se)
{
    // The game sets its folder later, so the log goes beside the plugin.
    OpenLog(PluginFolder() + "EngineInspector.log");
    g_handle = f4se->GetPluginHandle();
    g_game = new Fallout4;         // kept until the process ends, like the hooks that use it
    auto* messaging = static_cast<F4SEMessagingInterface*>(f4se->QueryInterface(kF4SEMessaging));
    if (!messaging || !messaging->RegisterListener(g_handle, "F4SE", &OnMessage)) {
        Log("F4SE's messages aren't available.");
        return false;
    }
    Log("Loaded.");
    return true;
}
