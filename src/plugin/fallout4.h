#pragma once
#include "../ui/game_link.h"
#include "call_counter.h"
#include "frame_timer.h"

#include <windows.h>
#include <dxgi.h>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace fo4 {

// Fallout4.exe 1.10.163, by address. Everything here comes from reading the decompilation.
class Fallout4 : public GameLink {
public:
    Fallout4();
    Fallout4(uint64_t base, uint64_t size) : base_(base), size_(size) {}   // for tests
    bool Recognised();                      // false: this isn't the exe the addresses are for
    bool CheckCode();                       // compares samples of the code in memory with known fingerprints
    IDXGISwapChain* SwapChain() const;      // null until the game has made it
    HWND Window() const;
    std::string UserFolder() const;         // ...\My Games\Fallout4, with a slash at the end

    std::string DataFolder() override;
    void LearnSettings(SettingDatabase& settings) override;
    std::vector<IniSource> ReadInis() override;
    std::optional<std::string> LiveValue(const SettingInfo& setting) override;
    bool SetValue(const SettingInfo& setting, const std::string& value, std::string& error) override;
    bool StartWatch(const FunctionDatabase& functions, uint32_t function, std::string& error) override;
    void StopWatch(uint32_t function) override;
    std::vector<WatchSample> Watches(const FunctionDatabase& functions) override;
    std::vector<CodePatch> FindPatches(const FunctionDatabase& functions, std::atomic<uint32_t>& progress) override;
    void FindTables(std::vector<ClassTable>& tables) override;
    void ReadTables(const FunctionDatabase& functions, const std::vector<ClassTable>& tables, std::vector<TableEntry>& entries,
                    std::vector<CodePatch>& patches) override;
    bool StartRecording(bool keep, std::string& error) override;
    void StopRecording() override;
    bool Recording() override;
    PerfRecording LastRecording() override;
    std::vector<PastRecording> Recordings() override;
    Timers TimersInUse() override;
    void UseAllTimers() override;
    bool StartSpeedTest(const FunctionDatabase& functions, const SettingInfo& setting, const std::string& other, std::string& error) override;
    bool SpeedTesting() override;
    std::vector<SpeedTest> SpeedTests() override;
    std::string SpeedTestLine();            // for the corner of the screen; also ends a test that is done
    ScreenSync Sync() override;
    void TurnOffSync(bool off) override;
    Check CheckFunctions(const FunctionDatabase& functions, std::string& list) override;
    std::vector<Check> Checks() override;
    std::string Facts() override;
    std::string EarlierFiles() override;
    std::string LoadText(const std::string& fileName) override;
    std::string SaveText(const std::string& fileName, const std::string& text) override;

private:
    std::string IniName(uint32_t pointer, const char* expected) const;

    uint64_t base_ = 0, size_ = 0;
    bool codeMatches_ = false;              // call counters and timers stay off without this
    int samples_ = 0, sameSamples_ = 0;
    int settingsFound_ = 0;
    int timers_ = -1;                       // Timers; -1: not looked up yet
    bool reportSaved_ = false;
    void SaveTimers(bool recording);
    FunctionBounds bounds_;                 // the exe's own list of functions; empty when it has none to speak of
    bool Allowed(uint32_t offset) const { return !bounds_.Count() || bounds_.At(offset) == FunctionBounds::Start; }
    frame_timer::Setup NewRecording();      // needs watchLock_
    bool NumberFor(const SettingInfo& setting, const std::string& value, uint32_t& bits, size_t& size, std::string& stored, std::string& error) const;
    int ForEachSetting(const std::function<void(uint32_t offset, const std::string& key, bool prefs)>& use) const;   // how many
    int ActivePlugins() const;
    void EndSpeedTest(bool keep);
    void SaveHistory(const PerfRecording& recording, const std::string& changes);
    std::string TakeSettings();             // notes all values now, and says what changed since the last time

    struct Testing {                        // a speed test that is running
        SpeedTest test;
        uint64_t address = 0;
        uint32_t bits[2] = {};
        size_t size = 0;
        std::vector<std::pair<uint64_t, uint64_t>> readers;   // address, calls before
        std::vector<uint64_t> started;      // counters that weren't on yet
    };
    mutable std::mutex testLock_;
    std::unique_ptr<Testing> testing_;
    std::atomic<bool> syncOff_{ false };    // the player's own choice; a speed test comes on top
    std::vector<SpeedTest> tested_;
    CallCounters counters_;
    mutable std::mutex watchLock_;          // also for the hooks of the timers
    std::unordered_map<uint32_t, uint64_t> watched_;   // function index -> address
};

std::string PluginFolder();                 // the folder this DLL is in, with a slash at the end

}  // namespace fo4
