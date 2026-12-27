#pragma once
#include "../core/code_scan.h"
#include "../core/ini_check.h"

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

    virtual std::string Facts() = 0;                            // version, log and loaded mods, for a test report
    virtual std::string SaveText(const std::string& fileName, const std::string& text) = 0;   // full path, or empty
};

}  // namespace fo4
