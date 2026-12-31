#pragma once
#include "../src/ui/game_link.h"

#include <map>

// Stands in for the running game: sample INI files and made-up numbers.
class PreviewLink : public fo4::GameLink {
public:
    explicit PreviewLink(std::string dataFolder) : folder_(std::move(dataFolder)) {}
    int tick = 0;

    std::string DataFolder() override { return folder_; }
    void LearnSettings(fo4::SettingDatabase&) override {}
    std::vector<fo4::IniSource> ReadInis() override
    {
        using fo4::IniRole;
        return {
            { fo4::ParseIni("Fallout4.ini",
                "[General]\nsLanguage=en\nuGridsToLoad=5\nuExterior Cell Buffer=36\niNumHWThreads=8\nbUseThreadedParticleSystem=1\n"
                "bUseThreadedMorpher=1\nbUseThreadedTempEffects=1\niPreloadSizeLimit=262144000\nbUseThreadedAI=1\n"
                "[BackgroundLoad]\nbUseMultiThreadedTrees=1\nbUseMultiThreadedFaceGen=1\nbUseBackgroundFileLoader=1\n"
                "bSelectivePurgeUnusedOnFastTravel=1\n[Papyrus]\nfUpdateBudgetMS=1.2\nfPostLoadUpdateTimeMS=500.0\n"
                "[Grass]\niMinGrassSize=20\n[Display]\nfSunShadowUpdateTime=0.25\n"), IniRole::Main },
            { fo4::ParseIni("Fallout4Custom.ini",
                "[Archive]\nbInvalidateOlderFiles=true\n[Display]\nbMultiThreadedRendering=1\n[General]\nuGridsToLoad=7\n"
                "fUpdateBudgetMS=2.4\n[Papyrus]\nfUpdateBudgetMS=2.4\n[Grass]\niMinGrassSize=40\nthis line is broken\n"), IniRole::Custom },
        };
    }
    std::optional<std::string> LiveValue(const fo4::SettingInfo& s) override
    {
        static const std::map<std::string, std::string> values = {
            { "uGridsToLoad:General", "5" }, { "iNumHWThreads:General", "8" }, { "fUpdateBudgetMS:Papyrus", "2.4" },
            { "iMinGrassSize:Grass", "75" }, { "bInvalidateOlderFiles:Archive", "0" }, { "fPostLoadUpdateTimeMS:Papyrus", "500" },
            { "uExterior Cell Buffer:General", "36" }, { "fSunShadowUpdateTime:Display", "0.25" },
            { "bSelectivePurgeUnusedOnFastTravel:BackgroundLoad", "1" } };
        if (const auto mine = changed_.find(s.key); mine != changed_.end())
            return mine->second;
        const auto it = values.find(s.key);
        return it == values.end() ? std::nullopt : std::optional(it->second);
    }
    bool SetValue(const fo4::SettingInfo& s, const std::string& value, std::string&) override { changed_[s.key] = value; return true; }
    void FindTables(std::vector<fo4::ClassTable>&) override {}
    void ReadTables(const fo4::FunctionDatabase& db, const std::vector<fo4::ClassTable>& tables, std::vector<fo4::TableEntry>& entries,
                    std::vector<fo4::CodePatch>& patches) override
    {
        entries.clear();
        const uint32_t f = db.Search("PlayerCharacter::UpdateCamera", 1).at(0);
        for (uint32_t i = 0; i < tables.size() && i < 3; ++i)
            entries.push_back({ f, i, 12 });
        if (!tables.empty())
            patches.push_back({ fo4::FunctionDatabase::npos, tables[0].offset, fo4::CodePatch::Table, "ExampleCamera.dll", tables[0].name + ", entry 0" });
    }
    std::string Facts() override { return "Preview\n"; }
    bool StartRecording(bool, std::string&) override { return recording_ = true; }
    void StopRecording() override { recording_ = false; }
    bool Recording() override { return recording_; }
    bool StartSpeedTest(const fo4::FunctionDatabase&, const fo4::SettingInfo&, const std::string&, std::string&) override { return true; }
    bool SpeedTesting() override { return false; }
    fo4::ScreenSync Sync() override { return sync; }
    void TurnOffSync(bool off) override { sync.overridden = off; }
    fo4::ScreenSync sync{ true, 144, 3, false };
    std::vector<fo4::SpeedTest> SpeedTests() override { return tests; }
    fo4::Check CheckFunctions(const fo4::FunctionDatabase&, std::string&) override { return { "The function list fits your game", fo4::Check::Passed, "" }; }
    std::vector<fo4::SpeedTest> tests;
    fo4::PerfRecording LastRecording() override { return sample; }
    std::vector<fo4::PastRecording> Recordings() override
    {
        fo4::PastRecording p{ sample.title, sample.Seconds(), {} };
        for (int i = 0; i < fo4::StCount; ++i)
            p.calls[static_cast<size_t>(i)] = sample.Calls(i);
        return { p };
    }
    fo4::Timers TimersInUse() override { return timers; }
    void UseAllTimers() override { timers = fo4::Timers::All; }
    fo4::Timers timers = fo4::Timers::All;
    std::vector<fo4::Check> Checks() override
    {
        return { { "Game code is 1.10.163", fo4::Check::Passed, "16 of 16 samples match" }, { "Display", fo4::Check::Info, "2560 x 1440, borderless window" } };
    }
    std::string EarlierFiles() override { return "None\n"; }
    std::string LoadText(const std::string& name) override { return files[name]; }
    std::map<std::string, std::string> files;
    fo4::PerfRecording sample;
    bool StartWatch(const fo4::FunctionDatabase&, uint32_t f, std::string&) override { watched_.push_back(f); return true; }
    void StopWatch(uint32_t f) override { std::erase(watched_, f); }
    std::vector<fo4::WatchSample> Watches(const fo4::FunctionDatabase& db) override
    {
        std::vector<fo4::WatchSample> out;
        for (const uint32_t f : watched_) {
            const auto users = db.UsedBy(f);
            const uint64_t rate = 1 + f % 40;
            out.push_back({ f, rate * static_cast<uint64_t>(tick) + static_cast<uint64_t>(tick / 13 % 7) * rate * 3, users.empty() ? fo4::FunctionDatabase::npos : users[0], {} });
        }
        return out;
    }
    std::vector<fo4::CodePatch> FindPatches(const fo4::FunctionDatabase& db, std::atomic<uint32_t>&) override
    {
        std::vector<fo4::CodePatch> out;
        const auto add = [&](const char* query, bool whole, const char* owner) {
            for (const uint32_t f : db.Search(query, 2))
                out.push_back({ f, db.Offset(f) + (whole ? 0 : 0x2C), whole ? fo4::CodePatch::Function : fo4::CodePatch::Call, owner, {} });
        };
        add("MemoryManager::Allocate", true, "ExampleFixes.dll");
        add("BSReadWriteLock::LockForRead", true, "ExampleFixes.dll");
        add("TESFile::DecompressCurrentForm", false, "ExampleFixes.dll");
        add("Main::OnIdle", false, "ExampleFramerate.dll");
        add("PlayerCharacter::UpdateCamera", false, "ExampleCamera.dll");
        return out;
    }
    std::string SaveText(const std::string& name, const std::string& text) override { files[name] = text; return "C:\\Users\\You\\Documents\\My Games\\Fallout4\\F4SE\\" + name; }

private:
    bool recording_ = false;
    std::string folder_;
    std::map<std::string, std::string> changed_;
    std::vector<uint32_t> watched_;
};
