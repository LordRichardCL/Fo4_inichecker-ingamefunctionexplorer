#include "fallout4.h"

#include "log.h"
#include "memory.h"

#include <bcrypt.h>
#include <psapi.h>
#include <dbghelp.h>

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
static constexpr uint32_t kLocalFolder = 0x5EDB530;     // char[260]: the AppData/Local/Fallout4 folder, ends in a slash
static constexpr uint32_t kUserFolder = 0x5EDB640;      // char[260]: the Documents/My Games/Fallout4 folder, ends in a slash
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

static std::string Sha256(const std::vector<uint8_t>& bytes)
{
    uint8_t hash[32] = {};
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, const_cast<PUCHAR>(bytes.data()), static_cast<ULONG>(bytes.size()), hash, sizeof hash) != 0)
        return {};
    std::string text;
    char two[3];
    for (const uint8_t b : hash) {
        std::snprintf(two, sizeof two, "%02x", b);
        text += two;
    }
    return text;
}

bool Fallout4::CheckCode()
{
    std::string text;
    if (!ReadFile(DataFolder() + "/fo4_fingerprints.tsv", text)) {
        Log("fo4_fingerprints.tsv is missing, so the game's code can't be checked.");
        return false;
    }
    int total = 0, same = 0;
    unsigned offset, size;
    char expected[65];
    for (size_t at = 0; at < text.size(); at = text.find('\n', at) == std::string::npos ? text.size() : text.find('\n', at) + 1) {
        if (std::sscanf(text.c_str() + at, "%x\t%u\t%64[0-9a-f]", &offset, &size, expected) != 3 || size > 65536)
            continue;
        ++total;
        std::vector<uint8_t> bytes(size);
        same += uint64_t(offset) + size <= size_ && ReadMemory(base_ + offset, bytes.data(), size) && Sha256(bytes) == expected;
    }
    // Other mods may have changed a few of these functions, so not every one has to match.
    Log("Game code check: " + std::to_string(same) + " of " + std::to_string(total) + " samples match 1.10.163.");
    codeMatches_ = total > 0 && same * 2 >= total;
    if (!codeMatches_)
        Log("That is too few, so call counters are off. Everything else still works.");
    return codeMatches_;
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

    std::string local, list;
    if (ReadText(base_ + kLocalFolder, local, 260) && ReadFile(local + "Plugins.txt", list))
        for (const std::string& name : ActivePluginInis(list))
            add("Data\\" + name, IniRole::Plugin);
    else
        Log("Plugins.txt can't be read, so the INI files of mods are left out.");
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

bool Fallout4::SetValue(const SettingInfo& setting, const std::string& value, std::string& error)
{
    const auto now = LiveValue(setting);       // also proves that the setting is where we think it is
    if (!now) {
        error = "This setting can't be reached in the running game.";
        return false;
    }
    const uint64_t address = base_ + setting.offset + kSettingValue;
    const char type = setting.key.front();
    std::string warning;
    const std::string stored = StoredValue(setting.key, value, warning);
    if (std::string_view("bichuf").find(type) == std::string_view::npos) {
        error = "Only numbers can be changed here.";
        return false;
    }
    if (!warning.empty() || stored.empty()) {
        error = type == 'b' ? "Type 1 for on or 0 for off." : type == 'f' ? "Type a number, such as 1.5." : "Type a whole number.";
        return false;
    }
    bool done;
    if (type == 'f') {
        const float number = std::strtof(stored.c_str(), nullptr);
        done = WriteMemory(address, &number, sizeof number);
    } else {
        const uint32_t number = static_cast<uint32_t>(std::strtoll(stored.c_str(), nullptr, 10));
        done = WriteMemory(address, &number, type == 'i' || type == 'u' ? 4 : 1);
    }
    if (!done)
        error = "The game's memory can't be changed there.";
    else
        Log("Changed " + setting.key + " from " + *now + " to " + stored);
    return done;
}

bool Fallout4::StartWatch(const FunctionDatabase& functions, uint32_t function, std::string& error)
{
    if (!codeMatches_) {
        error = "Counting is off, because the game's code isn't what this mod expects. See EngineInspector.log.";
        return false;
    }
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
    std::erase_if(patches, [&](const CodePatch& p) { return p.owner == self || (p.kind == CodePatch::Function && watched_.contains(p.function)); });
    Log("Places changed by mods: " + std::to_string(patches.size()));
    return patches;
}

static std::string PlainClassName(const std::string& symbol)
{
    char text[2048];
    if (!UnDecorateSymbolName(symbol.c_str(), text, sizeof text, UNDNAME_COMPLETE))
        return {};
    std::string name = text;
    const size_t end = name.rfind("::`vftable'");
    if (end == std::string::npos)
        return {};
    name.erase(end);
    for (const char* word : { "const ", "class ", "struct ", "enum ", "`anonymous namespace'::" })
        for (size_t at; (at = name.find(word)) != std::string::npos;)
            name.erase(at, std::strlen(word));
    return name.substr(0, 200);
}

void Fallout4::FindTables(std::vector<ClassTable>& tables)
{
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base_);
    const auto* headers = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base_ + static_cast<uint32_t>(dos->e_lfanew));
    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(headers);
    const size_t before = tables.size();
    for (int i = 0; i < headers->FileHeader.NumberOfSections; ++i) {
        const DWORD kind = section[i].Characteristics;
        if (!(kind & IMAGE_SCN_MEM_READ) || (kind & (IMAGE_SCN_MEM_WRITE | IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_DISCARDABLE)))
            continue;                          // tables live in the read-only data
        AddTablesFromTypes(reinterpret_cast<const uint8_t*>(base_), size_, base_, section[i].VirtualAddress,
                           section[i].VirtualAddress + section[i].Misc.VirtualSize, &PlainClassName, tables);
    }
    Log("Class tables: " + std::to_string(tables.size()) + ", " + std::to_string(tables.size() - before) + " of them only named by the game itself.");
}

void Fallout4::ReadTables(const FunctionDatabase& functions, const std::vector<ClassTable>& tables,
                          std::vector<TableEntry>& entries, std::vector<CodePatch>& patches)
{
    fo4::ReadTables(reinterpret_cast<const uint8_t*>(base_), size_, base_, functions, tables,
                    [this](uint64_t address) { return OwnerOfCode(address, base_, size_); }, entries, patches);
}

std::string Fallout4::Facts()
{
    std::string text = "Log\n---\n" + LogText() + "\nLoaded F4SE plugins, and DLLs in the game's folder\n---\n";
    char exe[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    const std::string game = Lower(fs::path(exe).parent_path().string());
    HMODULE modules[1024];
    DWORD bytes = 0;
    if (EnumProcessModules(GetCurrentProcess(), modules, sizeof modules, &bytes))
        for (DWORD i = 0; i < std::min<DWORD>(bytes / sizeof(HMODULE), 1024); ++i) {
            char path[MAX_PATH] = {};
            GetModuleFileNameA(modules[i], path, MAX_PATH);
            const std::string lower = Lower(path);
            if (lower.find("f4se") != std::string::npos || lower.starts_with(game))
                text += fs::path(path).filename().string() + "\n";
        }
    return text;
}

std::string Fallout4::SaveText(const std::string& fileName, const std::string& text)
{
    const std::string folder = UserFolder() + "F4SE\\";
    std::error_code error;
    fs::create_directories(fs::path(folder + fileName).parent_path(), error);
    std::ofstream out(folder + fileName, std::ios::binary);
    out << text;
    out.close();
    return out ? folder + fileName : std::string();
}

}  // namespace fo4
