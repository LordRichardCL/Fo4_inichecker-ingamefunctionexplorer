#pragma once
#include "../core/code_scan.h"
#include "../core/ini_check.h"
#include "../core/perf.h"
#include "../core/speed_test.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace fo4 {

struct WatchSample {
    uint32_t function = 0;         // index in the FunctionDatabase
    uint64_t calls = 0;            // since counting started
    uint32_t lastCaller = FunctionDatabase::npos;
    std::string lastCallerModule;  // set when the last caller is outside the exe
};

struct Check {
    std::string name;
    enum State { Failed, Passed, Info } state = Info;
    std::string detail;
};

// What the windows need from the running game. The plugin talks to Fallout 4; tests use a stand-in.
class GameLink {
public:
    virtual ~GameLink() = default;
    virtual std::string DataFolder() = 0;                       // where fo4_functions.bin and fo4_settings.tsv are
    virtual void LearnSettings(SettingDatabase& settings) = 0;  // takes the real names over from the game
    virtual std::vector<IniSource> ReadInis() = 0;
    virtual std::optional<std::string> LiveValue(const SettingInfo& setting) = 0;
    // Changes a number in the running game until it quits. Text settings can't be changed.
    virtual bool SetValue(const SettingInfo& setting, const std::string& value, std::string& error) = 0;

    virtual bool StartWatch(const FunctionDatabase& functions, uint32_t function, std::string& error) = 0;
    virtual void StopWatch(uint32_t function) = 0;
    virtual std::vector<WatchSample> Watches(const FunctionDatabase& functions) = 0;

    // These run on a background thread.
    virtual std::vector<CodePatch> FindPatches(const FunctionDatabase& functions, std::atomic<uint32_t>& progress) = 0;
    virtual void FindTables(std::vector<ClassTable>& tables) = 0;   // adds the ones the exe itself names
    virtual void ReadTables(const FunctionDatabase& functions, const std::vector<ClassTable>& tables,
                            std::vector<TableEntry>& entries, std::vector<CodePatch>& patches) = 0;

    // Times parts of the engine while you play. keep: write the result to a file.
    virtual bool StartRecording(bool keep, std::string& error) = 0;
    virtual void StopRecording() = 0;
    virtual bool Recording() = 0;
    virtual PerfRecording LastRecording() = 0;
    virtual std::vector<PastRecording> Recordings() = 0;        // of this session, without the ones that weren't kept
    virtual Timers TimersInUse() = 0;                           // fewer after the game went down while recording
    virtual void UseAllTimers() = 0;

    // Compares the setting's value now with another one while the game is played. It ends by itself, or with
    // StopRecording; either way the setting gets its value back.
    virtual bool StartSpeedTest(const FunctionDatabase& functions, const SettingInfo& setting, const std::string& other, std::string& error) = 0;
    virtual bool SpeedTesting() = 0;
    virtual std::vector<SpeedTest> SpeedTests() = 0;            // finished ones of this session, newest last

    virtual ScreenSync Sync() = 0;
    virtual void TurnOffSync(bool off) = 0;                     // until the game quits

    virtual Check CheckFunctions(const FunctionDatabase& functions, std::string& list) = 0;   // against the exe's own list
    virtual std::vector<Check> Checks() = 0;                    // what the plugin can tell about itself and the PC
    virtual std::string Facts() = 0;                            // version, log and loaded mods, for a test report
    virtual std::string EarlierFiles() = 0;                     // recent recordings, crash logs and the log of the last session
    virtual std::string LoadText(const std::string& fileName) = 0;   // written by SaveText before, or empty
    virtual std::string SaveText(const std::string& fileName, const std::string& text) = 0;   // full path, or empty
};

}  // namespace fo4
