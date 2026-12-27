#include "fallout4.h"

#include "log.h"
#include "memory.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace fo4 {

// Offsets from the start of the exe.
static constexpr uint32_t kIniSettings = 0x5EDB528;     // INISettingCollection*
static constexpr uint32_t kPrefSettings = 0x5B5BE58;    // INIPrefSettingCollection*
static constexpr uint32_t kSettingList = 0x118;         // in a collection: { Setting* item; node* next; }
static constexpr uint32_t kSettingValue = 0x08, kSettingKey = 0x10;
static constexpr uint32_t kRenderWindow = 0x609BF90;    // -> { HWND at 0, IDXGISwapChain* at 0x18 }
static constexpr uint32_t kUserFolder = 0x5EDB640;      // char[260]
static constexpr uint32_t kMainIni = 0x378E410, kCustomIni = 0x378E418, kPrefsIni = 0x378E420;   // const char*
static constexpr uint32_t kKnownSetting = 0x36D4898;    // iNumHWThreads:General

std::string PluginFolder()
{
    HMODULE module = nullptr;
    char path[MAX_PATH] = {};
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<const char*>(&PluginFolder), &module);
    GetModuleFileNameA(module, path, MAX_PATH);
    const std::string text = path;
    return text.substr(0, text.rfind('\\') + 1);
}

Fallout4::Fallout4()
{
    base_ = reinterpret_cast<uint64_t>(GetModuleHandleA(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base_);
    const auto* headers = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base_ + static_cast<uint32_t>(dos->e_lfanew));
    size_ = headers->OptionalHeader.SizeOfImage;
}

bool Fallout4::Recognised()
{
    uint64_t key = 0;
    std::string name;
    return size_ > kRenderWindow + 8 && Read(base_ + kKnownSetting + kSettingKey, key) && ReadText(key, name, 64) &&
           name == "iNumHWThreads:General";
}

IDXGISwapChain* Fallout4::SwapChain() const
{
    uint64_t window = 0, chain = 0;
    return Read(base_ + kRenderWindow, window) && window && Read(window + 0x18, chain) ? reinterpret_cast<IDXGISwapChain*>(chain) : nullptr;
}

HWND Fallout4::Window() const
{
    uint64_t window = 0, handle = 0;
    return Read(base_ + kRenderWindow, window) && window && Read(window, handle) ? reinterpret_cast<HWND>(handle) : nullptr;
}

std::string Fallout4::UserFolder() const
{
    std::string folder;
    return ReadText(base_ + kUserFolder, folder, 260) ? folder : std::string();
}

std::string Fallout4::DataFolder() { return PluginFolder() + "EngineInspector"; }

void Fallout4::LearnSettings(SettingDatabase& settings)
{
    int count = 0;
    for (const bool prefs : { false, true }) {
        uint64_t collection = 0;
        if (!Read(base_ + (prefs ? kPrefSettings : kIniSettings), collection) || !collection)
            continue;
        struct Node { uint64_t item, next; } node{};
        uint64_t at = collection + kSettingList;
        for (int steps = 0; at && steps < 20000 && Read(at, node); ++steps, at = node.next) {
            uint64_t key = 0;
            std::string name;
            // Settings that a mod added live outside the exe. They have no place in the list of the game's own.
            if (node.item < base_ || node.item >= base_ + size_ || !Read(node.item + kSettingKey, key) || !ReadText(key, name, 256) || name.empty())
                continue;
            settings.Learn(static_cast<uint32_t>(node.item - base_), name, prefs);
            ++count;
        }
    }
    if (count > 1000)
        settings.SetComplete();
    Log("Settings found in the running game: " + std::to_string(count));
}

std::string Fallout4::IniName(uint32_t pointer, const char* expected) const
{
    uint64_t text = 0;
    std::string name;
    return Read(base_ + pointer, text) && ReadText(text, name, 260) && name.ends_with(".ini") ? name : expected;
}

std::vector<IniSource> Fallout4::ReadInis()
{
    std::vector<IniSource> sources;
    const std::string folder = UserFolder();
    const auto add = [&sources](const std::string& path, IniRole role) {
        std::error_code error;
        if (fs::exists(path, error))
            sources.push_back({ LoadIni(fs::path(path).filename().string(), path), role });
    };
    add(folder + IniName(kMainIni, "Fallout4.ini"), IniRole::Main);
    add(folder + IniName(kCustomIni, "Fallout4Custom.ini"), IniRole::Custom);
    add(folder + IniName(kPrefsIni, "Fallout4Prefs.ini"), IniRole::Prefs);

    std::vector<std::string> plugins;
    std::error_code error;
    for (const auto& item : fs::directory_iterator("Data", error))
        if (EqualNoCase(item.path().extension().string(), ".ini"))
            for (const char* type : { ".esp", ".esm", ".esl" })
                if (fs::exists(fs::path(item.path()).replace_extension(type), error)) {
                    plugins.push_back(item.path().string());
                    break;
                }
    std::sort(plugins.begin(), plugins.end());
    for (const std::string& path : plugins)
        add(path, IniRole::Plugin);
    return sources;
}

std::optional<std::string> Fallout4::LiveValue(const SettingInfo& setting)
{
    const uint64_t object = base_ + setting.offset;
    uint64_t key = 0, raw = 0;
    std::string name;
    if (setting.offset + 0x18ull > size_ || setting.key.empty() || !Read(object + kSettingKey, key) || !ReadText(key, name, 256) ||
        !EqualNoCase(name, setting.key) || !Read(object + kSettingValue, raw))
        return std::nullopt;
    const uint32_t bits = static_cast<uint32_t>(raw);
    char text[64];
    switch (name.front()) {
    case 'b': return (bits & 0xFF) ? "1" : "0";
    case 'i': return std::to_string(static_cast<int32_t>(bits));
    case 'u': return std::to_string(bits);
    case 'c': return std::to_string(static_cast<int>(static_cast<signed char>(bits)));
    case 'h': return std::to_string(bits & 0xFF);
    case 'f': {
        float value;
        std::memcpy(&value, &bits, sizeof value);
        std::snprintf(text, sizeof text, "%g", value);
        return text;
    }
    case 'r': std::snprintf(text, sizeof text, "%u,%u,%u", bits >> 24, bits >> 16 & 255, bits >> 8 & 255); return text;
    case 'a': std::snprintf(text, sizeof text, "%u,%u,%u,%u", bits >> 24, bits >> 16 & 255, bits >> 8 & 255, bits & 255); return text;
    case 's':
    case 'S': return ReadText(raw, name, 1024) ? std::optional(name) : std::nullopt;
    default: return std::nullopt;
    }
}

bool Fallout4::StartWatch(const FunctionDatabase& functions, uint32_t function, std::string& error)
{
    std::scoped_lock hold(watchLock_);
    const uint64_t address = base_ + functions.Offset(function);
    Log("Start counting " + functions.Name(function));   // first, so the log names it if the game doesn't survive
    if (!counters_.Start(address, functions.Size(function), error)) {
        Log("  " + error);
        return false;
    }
    watched_[function] = address;
    return true;
}

void Fallout4::StopWatch(uint32_t function)
{
    std::scoped_lock hold(watchLock_);
    if (const auto it = watched_.find(function); it != watched_.end()) {
        counters_.Stop(it->second);
        watched_.erase(it);
    }
}

std::vector<WatchSample> Fallout4::Watches(const FunctionDatabase& functions)
{
    std::scoped_lock hold(watchLock_);
    std::vector<WatchSample> samples;
    for (const auto& [function, address] : watched_) {
        WatchSample s;
        uint64_t from = 0;
        s.function = function;
        if (!counters_.Sample(address, s.calls, from))
            continue;
        if (from >= base_ && from < base_ + size_)
            s.lastCaller = functions.Find(static_cast<uint32_t>(from - base_));
        else if (from)
            s.lastCallerModule = ModuleAt(from);
        samples.push_back(std::move(s));
    }
    std::sort(samples.begin(), samples.end(), [](const WatchSample& a, const WatchSample& b) { return a.function < b.function; });
    return samples;
}

std::vector<CodePatch> Fallout4::FindPatches(const FunctionDatabase& functions, std::atomic<uint32_t>& progress)
{
    auto patches = fo4::FindPatches(reinterpret_cast<const uint8_t*>(base_), size_, base_, functions,
                                    [this](uint64_t address) { return OwnerOfCode(address, base_, size_); }, &progress);
    // Leave out our own counters.
    std::scoped_lock hold(watchLock_);
    const std::string self = ModuleAt(reinterpret_cast<uint64_t>(&PluginFolder));
    std::erase_if(patches, [&](const CodePatch& p) { return p.owner == self || (p.whole && watched_.contains(p.function)); });
    Log("Places changed by mods: " + std::to_string(patches.size()));
    return patches;
}

std::string Fallout4::SaveText(const std::string& fileName, const std::string& text)
{
    const std::string folder = UserFolder() + "F4SE\\";
    std::error_code error;
    fs::create_directories(folder, error);
    std::ofstream out(folder + fileName, std::ios::binary);
    out << text;
    out.close();
    return out ? folder + fileName : std::string();
}

}  // namespace fo4
