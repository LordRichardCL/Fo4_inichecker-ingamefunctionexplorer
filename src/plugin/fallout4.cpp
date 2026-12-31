#include "fallout4.h"

#include "frame_timer.h"
#include "log.h"
#include "overlay.h"
#include "memory.h"

#include <bcrypt.h>
#include <psapi.h>
#include <dbghelp.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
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
static constexpr uint32_t kPlayer = 0x5AA4388;           // PlayerCharacter*
static constexpr uint32_t kParentCell = 0xB8, kPosition = 0xD0, kFormId = 0x14, kCellFlags = 0x40;
static constexpr uint32_t kUi = 0x58D0898, kPauseMenus = 0x1E0;   // UI*, and its number of open menus that pause
static constexpr uint32_t kMain = 0x5AA4278, kQuitGame = 0x24;    // Main*, and its bool that ends the main loop
static constexpr uint32_t kRenderer = 0x609BF80, kRefreshRate = 0x1C;   // RendererData*, and its DXGI_RATIONAL
static constexpr uint32_t kShaderHitch = 0x6541F94;     // bool: a shader was compiled since Main::OnIdle last looked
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
    samples_ = total, sameSamples_ = same;
    // The real exe lists over 200,000 functions. With that list no timer or counter can end up in the wrong place.
    bounds_.Read(reinterpret_cast<const uint8_t*>(base_), size_);
    Log("Functions the game itself lists: " + std::to_string(bounds_.Count()));
    if (bounds_.Count() < 100000)
        bounds_ = {};
    codeMatches_ = total > 0 && same * 2 >= total;
    if (!codeMatches_)
        Log("That is too few, so call counters and recording are off. Everything else still works.");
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

int Fallout4::ForEachSetting(const std::function<void(uint32_t offset, const std::string& key, bool prefs)>& use) const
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
            use(static_cast<uint32_t>(node.item - base_), name, prefs);
            ++count;
        }
    }
    return count;
}

void Fallout4::LearnSettings(SettingDatabase& settings)
{
    const int count = ForEachSetting([&](uint32_t offset, const std::string& key, bool prefs) { settings.Learn(offset, key, prefs); });
    settingsFound_ = count;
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

bool Fallout4::NumberFor(const SettingInfo& setting, const std::string& value, uint32_t& bits, size_t& size, std::string& stored, std::string& error) const
{
    const char type = setting.key.front();
    std::string warning;
    stored = StoredValue(setting.key, value, warning);
    if (std::string_view("bichuf").find(type) == std::string_view::npos) {
        error = "Only numbers can be changed here.";
        return false;
    }
    if (!warning.empty() || stored.empty()) {
        error = type == 'b' ? "Type 1 for on or 0 for off." : type == 'f' ? "Type a number, such as 1.5." : "Type a whole number.";
        return false;
    }
    if (type == 'f') {
        const float number = std::strtof(stored.c_str(), nullptr);
        std::memcpy(&bits, &number, sizeof bits);
    } else {
        bits = static_cast<uint32_t>(std::strtoll(stored.c_str(), nullptr, 10));
    }
    size = type == 'f' || type == 'i' || type == 'u' ? 4 : 1;
    return true;
}

bool Fallout4::SetValue(const SettingInfo& setting, const std::string& value, std::string& error)
{
    const auto now = LiveValue(setting);       // also proves that the setting is where we think it is
    if (!now) {
        error = "This setting can't be reached in the running game.";
        return false;
    }
    uint32_t bits = 0;
    size_t size = 0;
    std::string stored;
    if (!NumberFor(setting, value, bits, size, stored, error))
        return false;
    if (!WriteMemory(base_ + setting.offset + kSettingValue, &bits, size)) {
        error = "The game's memory can't be changed there.";
        return false;
    }
    Log("Changed " + setting.key + " from " + *now + " to " + stored);
    return true;
}

bool Fallout4::StartWatch(const FunctionDatabase& functions, uint32_t function, std::string& error)
{
    if (!codeMatches_) {
        error = "Counting is off, because the game's code isn't what this mod expects. See EngineInspector.log.";
        return false;
    }
    std::scoped_lock hold(watchLock_);
    const uint64_t address = base_ + functions.Offset(function);
    if (bounds_.Count() && bounds_.At(functions.Offset(function)) == FunctionBounds::Inside) {
        error = "The game's own list says that this address is in the middle of another function, so it can't be counted.";
        return false;
    }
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
    if (frame_timer::Running())
        std::erase_if(patches, [&](const CodePatch& p) {
            return p.kind == CodePatch::Function && std::any_of(kStages.begin(), kStages.begin() + StHooked, [&](const Stage& s) { return s.offset == functions.Offset(p.function); });
        });
    {
        std::scoped_lock test(testLock_);
        if (testing_)
            std::erase_if(patches, [&](const CodePatch& p) {
                return p.kind == CodePatch::Function && std::any_of(testing_->started.begin(), testing_->started.end(), [&](uint64_t a) { return a == base_ + functions.Offset(p.function); });
            });
    }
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

static std::string DateAndTime(const char* format)
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    char text[64];
    std::snprintf(text, sizeof text, format, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return text;
}

static std::vector<std::string> ModulesInGameFolder()
{
    std::vector<std::string> names;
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
                names.push_back(fs::path(path).filename().string());
        }
    return names;
}

bool Fallout4::StartRecording(bool keep, std::string& error)
{
    if (!codeMatches_) {
        error = "Recording is off, because the game's code isn't what this mod expects. See EngineInspector.log.";
        return false;
    }
    TimersInUse();
    std::scoped_lock hold(watchLock_);
    if (frame_timer::Running())
        return true;
    frame_timer::Setup setup = NewRecording();
    if (keep) {
        const std::string date = DateAndTime("%04d-%02d-%02d_%02d-%02d-%02d");
        const std::string changes = TakeSettings();
        setup.save = [this, date, changes](const PerfRecording& recording) {
            if (SaveText("EngineInspector_performance_" + date + ".txt", HideUserNames(recording.Report())).empty())
                Log("The recording could not be saved.");
            else
                SaveHistory(recording, changes);
        };
        std::string dlls;
        for (const std::string& name : ModulesInGameFolder())
            dlls += (dlls.empty() ? "" : ", ") + name;
        setup.notes.push_back(std::to_string(ActivePlugins()) + " active plugins; loaded " + dlls);
        if (!changes.empty())
            setup.notes.push_back("Settings changed since the recording before: " + changes);
    }
    SaveTimers(true);
    if (frame_timer::Start(counters_, std::move(setup), DateAndTime("%04d-%02d-%02d %02d:%02d:%02d"), error))
        return true;
    SaveTimers(false);
    return false;
}

frame_timer::Setup Fallout4::NewRecording()
{
    const Timers timers = static_cast<Timers>(timers_);
    frame_timer::Setup setup;
    setup.timers = timers;
    setup.allowed = [this](uint32_t offset) { return Allowed(offset); };
    if (timers != Timers::All)
        setup.notes.push_back(timers == Timers::MainLoop ? "fewer functions are timed, because the game ended during a recording before"
                                                         : "no functions are timed, because the game ended during recordings before. This shows stutters but not their cause.");
    setup.base = base_;
    setup.mainThread = GetWindowThreadProcessId(Window(), nullptr);
    const HWND window = Window();
    setup.describe = [this, window](PerfFrame& frame) {
        uint64_t ui = 0;
        uint32_t menus = 0;
        uint8_t shader = 0;
        frame.menu = Read(base_ + kUi, ui) && ui && Read(ui + kPauseMenus, menus) && menus > 0;
        frame.shaders = Read(base_ + kShaderHitch, shader) && shader == 1;
        const bool away = overlay::WasAway();
        frame.ignore = away || overlay::IsOpen() || GetForegroundWindow() != window;
    };
    setup.leaving = [this] {
        uint64_t main = 0;
        uint8_t quit = 0;
        return Read(base_ + kMain, main) && main && Read(main + kQuitGame, quit) && quit == 1;
    };
    setup.leave = [this] {
        Log("The game is quitting.");
        StopRecording();
    };
    setup.place = [this] {
        Place place;
        uint64_t player = 0, cell = 0;
        float at[3] = {};
        uint8_t flags = 0;
        if (Read(base_ + kPlayer, player) && player && Read(player + kParentCell, cell) && cell && Read(player + kPosition, at) &&
            Read(cell + kFormId, place.cell) && Read(cell + kCellFlags, flags)) {
            place.known = true;
            place.interior = flags & 1;
            place.x = at[0], place.y = at[1], place.z = at[2];
        }
        return place;
    };
    return setup;
}

int Fallout4::ActivePlugins() const
{
    std::string local, list;
    return ReadText(base_ + kLocalFolder, local, 260) && ReadFile(local + "Plugins.txt", list) ? static_cast<int>(std::count(list.begin(), list.end(), '*')) : 0;
}

std::string Fallout4::TakeSettings()
{
    std::string now;
    ForEachSetting([&](uint32_t offset, const std::string& key, bool) {
        SettingInfo s;
        s.key = key, s.offset = offset;
        std::string value = LiveValue(s).value_or("");
        std::replace_if(value.begin(), value.end(), [](char c) { return c == '\t' || c == '\n' || c == '\r' || c == ';'; }, ' ');
        now += key + "\t" + value + "\n";
    });
    static constexpr const char* kFile = "EngineInspector_last_settings.tsv";
    const std::string before = LoadText(kFile);
    SaveText(kFile, now);
    return DescribeChanges(before, now);
}

static constexpr const char* kHistoryFile = "EngineInspector_history.tsv";
static constexpr const char* kSpeedTestFile = "EngineInspector_speed_tests.txt";

void Fallout4::SaveHistory(const PerfRecording& recording, const std::string& changes)
{
    if (recording.Seconds() < 5)
        return;
    std::vector<HistoryRow> rows = ParseHistory(LoadText(kHistoryFile));
    std::erase_if(rows, [&](const HistoryRow& r) { return r.title == recording.title; });     // from when it was still running
    HistoryRow row{ recording.title, recording.Seconds(), recording.AverageFps(), recording.LowFps(0.01), recording.Percentile(0.5), recording.StutterCount(), ActivePlugins(), 0, changes };
    for (const CauseSum& c : recording.Causes())
        row.lost += c.lost;
    rows.push_back(std::move(row));
    if (rows.size() > 200)
        rows.erase(rows.begin(), rows.end() - 200);
    SaveText(kHistoryFile, HideUserNames(FormatHistory(rows)));
}

// ---- Speed tests ----------------------------------------------------------------------------------------------------

bool Fallout4::StartSpeedTest(const FunctionDatabase& functions, const SettingInfo& setting, const std::string& other, std::string& error)
{
    if (!codeMatches_) {
        error = "Speed tests are off, because the game's code isn't what this mod expects. See EngineInspector.log.";
        return false;
    }
    TimersInUse();
    std::scoped_lock hold(watchLock_);
    if (frame_timer::Running()) {
        error = "Stop the recording first.";
        return false;
    }
    const auto now = LiveValue(setting);
    auto testing = std::make_unique<Testing>();
    Testing& t = *testing;
    t.address = base_ + setting.offset + kSettingValue;
    std::string stored;
    if (!now || !NumberFor(setting, other, t.bits[1], t.size, stored, error) || !ReadMemory(t.address, &t.bits[0], t.size)) {
        if (error.empty())
            error = "This setting can't be reached in the running game.";
        return false;
    }
    if (std::memcmp(&t.bits[0], &t.bits[1], t.size) == 0) {
        error = "Type a value that differs from the one in use, " + *now + ".";
        return false;
    }
    t.test.setting = setting.key, t.test.first = *now, t.test.second = stored;
    t.test.date = DateAndTime("%04d-%02d-%02d %02d:%02d:%02d");
    t.test.readers = static_cast<int>(setting.readers.size());
    Log("Speed test: " + setting.key + ", " + *now + " against " + stored);
    for (const uint32_t offset : setting.readers) {
        const uint32_t f = functions.Find(offset);
        if (f == FunctionDatabase::npos || t.readers.size() >= 12 || (bounds_.Count() && bounds_.At(functions.Offset(f)) == FunctionBounds::Inside))
            continue;
        const uint64_t address = base_ + functions.Offset(f);
        uint64_t calls = 0, from = 0;
        std::string ignored;
        if (!counters_.Sample(address, calls, from)) {
            if (!counters_.Start(address, functions.Size(f), ignored))
                continue;
            t.started.push_back(address);
            counters_.Sample(address, calls, from);
        }
        t.readers.emplace_back(address, calls);
    }
    t.test.readersWatched = static_cast<int>(t.readers.size());

    frame_timer::Setup setup = NewRecording();
    setup.each = [this](const PerfFrame& frame) {
        std::scoped_lock hold(testLock_);
        if (testing_ && testing_->test.Add(frame))
            WriteMemory(testing_->address, &testing_->bits[testing_->test.Second()], testing_->size);
    };
    {
        std::scoped_lock change(testLock_);
        t.test.syncOff = overlay::Interval() > 0;
        testing_ = std::move(testing);
        overlay::NoSync(true);
    }
    SaveTimers(true);
    if (frame_timer::Start(counters_, std::move(setup), "speed test", error))
        return true;
    SaveTimers(false);
    EndSpeedTest(false);
    return false;
}

// Once the timers are off. Puts the value back and keeps the result.
void Fallout4::EndSpeedTest(bool keep)
{
    std::scoped_lock hold(testLock_);
    if (!testing_)
        return;
    Testing& t = *testing_;
    WriteMemory(t.address, &t.bits[0], t.size);
    overlay::NoSync(syncOff_);
    for (const auto& [address, before] : t.readers) {
        uint64_t calls = 0, from = 0;
        if (counters_.Sample(address, calls, from) && calls > before)
            t.test.readerCalls += calls - before;
    }
    for (const uint64_t address : t.started)
        counters_.Stop(address);
    Log("Speed test over. " + t.test.setting + " is back to " + t.test.first + ". " + t.test.Verdict());
    if (keep) {
        if (t.test.Done())
            SaveText(kSpeedTestFile, LoadText(kSpeedTestFile) + t.test.Report() + "\n");
        tested_.push_back(std::move(t.test));
    }
    testing_.reset();
}

bool Fallout4::SpeedTesting()
{
    std::scoped_lock hold(testLock_);
    return testing_ != nullptr;
}

std::vector<SpeedTest> Fallout4::SpeedTests()
{
    std::scoped_lock hold(testLock_);
    return tested_;
}

std::string Fallout4::SpeedTestLine()
{
    bool done;
    char text[160];
    {
        std::scoped_lock hold(testLock_);
        if (!testing_)
            return {};
        const SpeedTest& t = testing_->test;
        done = t.Done();
        std::snprintf(text, sizeof text, "SPEED TEST %.0f%%   %s = %s   %.0f s left, stand still", t.Progress() * 100, t.setting.substr(0, t.setting.find(':')).c_str(),
                      (t.Second() ? t.second : t.first).c_str(), t.SecondsLeft());
    }
    if (!done)
        return text;
    StopRecording();
    return {};
}

ScreenSync Fallout4::Sync()
{
    ScreenSync sync;
    uint64_t renderer = 0;
    uint32_t rate[2] = {};
    sync.interval = overlay::Interval();
    if (sync.interval < 0 || !Read(base_ + kRenderer, renderer) || !renderer || !Read(renderer + kRefreshRate, rate) || !rate[1] || !rate[0])
        return sync;
    sync.refresh = static_cast<double>(rate[0]) / rate[1];
    sync.known = sync.refresh > 20 && sync.refresh < 1000;
    sync.overridden = overlay::SyncIgnored() && sync.interval > 0;
    return sync;
}

void Fallout4::TurnOffSync(bool off)
{
    syncOff_ = off;
    overlay::NoSync(off || SpeedTesting());
    Log(off ? "V-Sync turned off" : "V-Sync back to the game's choice");
}

Check Fallout4::CheckFunctions(const FunctionDatabase& functions, std::string& list)
{
    if (!bounds_.Count())
        return { "The function list fits your game", Check::Info, "this exe has no list of its own to compare with" };
    uint32_t starts = 0, inside = 0;
    for (uint32_t f = 0; f < functions.Count(); ++f) {
        const auto place = bounds_.At(functions.Offset(f));
        starts += place == FunctionBounds::Start;
        if (place == FunctionBounds::Inside && ++inside <= 300) {
            char at[16];
            std::snprintf(at, sizeof at, "%X\t", functions.Offset(f));
            list += at + functions.Name(f) + "\n";
        }
    }
    int timers = 0;
    for (int i = 0; i < StHooked; ++i)
        timers += Allowed(kStages[static_cast<size_t>(i)].offset);
    const bool good = inside * 100ull < functions.Count() && timers == StHooked;
    return { "The function list fits your game", good ? Check::Passed : Check::Failed,
             std::to_string(starts) + " of " + std::to_string(functions.Count()) + " start where the game says, " + std::to_string(inside) + " don't, the rest are too small to be listed; " +
                 std::to_string(timers) + " of " + std::to_string(static_cast<int>(StHooked)) + " timed ones fit" };
}

// A small file says whether a recording is running. If it still says so when the game starts, the game went down in the
// middle of one, and the timers may be why. A second try with the same timers would only end the same way.
static constexpr const char* kTimersFile = "EngineInspector_recorder.txt";

void Fallout4::SaveTimers(bool recording)
{
    SaveText(kTimersFile, "timers=" + std::to_string(timers_) + "\nrecording=" + (recording ? "1" : "0") + "\n");
}

Timers Fallout4::TimersInUse()
{
    if (timers_ < 0) {
        const std::string text = LoadText(kTimersFile);
        const size_t at = text.find("timers=");
        timers_ = at == std::string::npos ? 0 : std::clamp(std::atoi(text.c_str() + at + 7), 0, 2);
        if (text.find("recording=1") != std::string::npos && timers_ < 2) {
            ++timers_;
            Log("The game ended during the last recording, so the next one uses fewer timers.");
            SaveTimers(false);
        }
    }
    return static_cast<Timers>(timers_);
}

void Fallout4::UseAllTimers()
{
    timers_ = 0;
    SaveTimers(Recording());
}

void Fallout4::StopRecording()
{
    std::scoped_lock hold(watchLock_);
    if (!frame_timer::Running())
        return;
    frame_timer::Stop(counters_);
    SaveTimers(false);
    EndSpeedTest(true);
}

bool Fallout4::Recording() { return frame_timer::Running(); }
PerfRecording Fallout4::LastRecording() { return frame_timer::Result(); }
std::vector<PastRecording> Fallout4::Recordings() { return frame_timer::Past(); }

static std::string RegistryText(const char* key, const char* name)
{
    char text[256] = {};
    DWORD size = sizeof text - 1;
    return RegGetValueA(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_SZ, nullptr, text, &size) == ERROR_SUCCESS ? std::string(Trim(text)) : std::string("unknown");
}

std::vector<Check> Fallout4::Checks()
{
    std::vector<Check> checks;
    const auto add = [&checks](const char* name, Check::State state, std::string detail) { checks.push_back({ name, state, std::move(detail) }); };
    add("Game code is 1.10.163", codeMatches_ ? Check::Passed : Check::Failed,
        std::to_string(sameSamples_) + " of " + std::to_string(samples_) + " samples match");
    add("The game's settings can be read", settingsFound_ > 2000 ? Check::Passed : Check::Failed, std::to_string(settingsFound_) + " found, about 2,300 expected");

    uint64_t player = 0, cell = 0, ui = 0;
    uint32_t menus = 0;
    const bool uiFound = Read(base_ + kUi, ui) && ui && Read(ui + kPauseMenus, menus) && menus < 100;
    add("The game's menus can be read", uiFound ? Check::Passed : Check::Failed, uiFound ? std::to_string(menus) + " pausing the game now" : "");
    Read(base_ + kPlayer, player);
    if (player)
        Read(player + kParentCell, cell);
    add("Where you are", Check::Info, cell ? "in the world" : player ? "main menu, no save loaded" : "no player yet");

    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof memory;
    GlobalMemoryStatusEx(&memory);
    SYSTEM_INFO system;
    GetSystemInfo(&system);
    add("Processor and memory", Check::Info,
        RegistryText("HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", "ProcessorNameString") + ", " + std::to_string(system.dwNumberOfProcessors) +
            " threads, " + std::to_string((memory.ullTotalPhys + (1ull << 29)) >> 30) + " GB, Windows build " +
            RegistryText("SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", "CurrentBuild"));

    if (IDXGISwapChain* chain = SwapChain()) {
        std::string card = "unknown card";
        IDXGIDevice* device = nullptr;
        IDXGIAdapter* adapter = nullptr;
        DXGI_ADAPTER_DESC about{};
        if (SUCCEEDED(chain->GetDevice(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&device)))) {
            if (SUCCEEDED(device->GetAdapter(&adapter))) {
                if (SUCCEEDED(adapter->GetDesc(&about))) {
                    char name[256] = {};
                    WideCharToMultiByte(CP_UTF8, 0, about.Description, -1, name, sizeof name - 1, nullptr, nullptr);
                    card = std::string(name) + ", " + std::to_string(about.DedicatedVideoMemory >> 20) + " MB";
                }
                adapter->Release();
            }
            device->Release();
        }
        add("Graphics card", Check::Info, card);
        DXGI_SWAP_CHAIN_DESC screen{};
        BOOL full = FALSE;
        chain->GetDesc(&screen);
        chain->GetFullscreenState(&full, nullptr);
        const bool border = GetWindowLongPtrA(Window(), GWL_STYLE) & WS_CAPTION;
        add("Display", Check::Info, std::to_string(screen.BufferDesc.Width) + " x " + std::to_string(screen.BufferDesc.Height) +
            (full ? ", fullscreen" : border ? ", windowed" : ", borderless window") + ", format " + std::to_string(screen.BufferDesc.Format) +
            ", swap effect " + std::to_string(screen.SwapEffect));
    }
    if (const ScreenSync sync = Sync(); sync.known)
        add("Frame rate limit", Check::Info, DescribeSync(sync));
    std::string extras;
    for (const std::string& name : ModulesInGameFolder())
        for (const char* known : { "d3d11.dll", "dxgi.dll", "d3dcompiler_46e.dll", "enb", "reshade", "nvngx", "sl.", "amd_fidelityfx", "libxess", "dinput8.dll", "winhttp.dll" })
            if (Lower(name).starts_with(known)) {
                extras += (extras.empty() ? "" : ", ") + name;
                break;
            }
    add("Graphics add-ons in the game's folder", Check::Info, extras.empty() ? "none found" : extras);
    return checks;
}

// Files from our folder that were written in the last days, newest first.
static std::vector<fs::path> Recent(const std::string& folder, std::string_view start, size_t limit)
{
    std::vector<std::pair<fs::file_time_type, fs::path>> found;
    std::error_code error;
    const auto oldest = fs::file_time_type::clock::now() - std::chrono::hours(72);
    for (fs::directory_iterator at(folder, error), end; !error && at != end; at.increment(error)) {
        const std::string name = Lower(at->path().filename().string());
        std::error_code unreadable;
        const auto time = fs::last_write_time(at->path(), unreadable);
        if (!unreadable && time >= oldest && name.starts_with(start) && (name.ends_with(".log") || name.ends_with(".txt")))
            found.emplace_back(time, at->path());
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<fs::path> paths;
    for (size_t i = 0; i < found.size() && i < limit; ++i)
        paths.push_back(found[i].second);
    return paths;
}

std::string Fallout4::EarlierFiles()
{
    const std::string folder = UserFolder() + "F4SE\\";
    std::string text;
    const auto add = [&text](const fs::path& path, size_t limit, bool end) {
        std::string content;
        if (!ReadFile(path.string(), content))
            return;
        text += "\n\n---- " + path.filename().string() + ", " + std::to_string(content.size()) + " bytes" + (content.size() > limit ? ", shortened" : "") + "\n\n";
        text += content.size() <= limit ? content : end ? content.substr(content.size() - limit) : content.substr(0, limit);
    };
    const auto crashes = Recent(folder, "crash-", 3);
    text += crashes.empty() ? "No crash logs from the last three days.\n" : "";
    for (const fs::path& path : crashes)
        add(path, 250'000, false);
    for (const char* name : { kHistoryFile, kSpeedTestFile })
        add(folder + name, 100'000, true);
    for (const fs::path& path : Recent(folder, "engineinspector_performance_", 6))
        add(path, 400'000, false);
    for (const fs::path& path : Recent(folder, "engineinspector_previous", 3))
        add(path, 60'000, true);
    for (const char* name : { "f4se.log", "Buffout4.log" })
        add(folder + name, 60'000, true);
    std::string local, list;
    if (ReadText(base_ + kLocalFolder, local, 260) && ReadFile(local + "Plugins.txt", list)) {
        text += "\n\n---- Active plugins\n\n";
        for (size_t at = 0; at < list.size();) {
            const size_t end = std::min(list.find('\n', at), list.size());
            if (list[at] == '*')
                text += std::string(Trim(std::string_view(list).substr(at + 1, end - at - 1))) + "\n";
            at = end + 1;
        }
    }
    return text;
}

std::string Fallout4::LoadText(const std::string& fileName)
{
    std::string text;
    return ReadFile(UserFolder() + "F4SE\\" + fileName, text) ? text : std::string();
}

std::string Fallout4::Facts()
{
    std::string text = "Log\n---\n" + LogText() + "\nLoaded F4SE plugins, and DLLs in the game's folder\n---\n";
    for (const std::string& name : ModulesInGameFolder())
        text += name + "\n";
    return text;
}

std::string Fallout4::SaveText(const std::string& fileName, const std::string& text)
{
    const std::string folder = UserFolder() + "F4SE\\";
    std::error_code error;
    fs::create_directories(fs::path(folder + fileName).parent_path(), error);
    if (fileName == "EngineInspector_test_report.txt" && !reportSaved_) {   // keep the ones of other sessions
        reportSaved_ = true;
        const std::string older = folder + "EngineInspector_test_report_before_" + DateAndTime("%04d-%02d-%02d_%02d-%02d-%02d") + ".txt";
        fs::rename(folder + fileName, older, error);
    }
    std::ofstream out(folder + fileName, std::ios::binary);
    out << text;
    out.close();
    return out ? folder + fileName : std::string();
}

}  // namespace fo4
