#pragma once
#include "game_link.h"

#include <deque>
#include <future>
#include <memory>
#include <unordered_map>

namespace fo4 {

// The window. Draw() is called once a frame while it is open.
class Inspector {
public:
    explicit Inspector(GameLink& game);
    ~Inspector();

    void Draw(bool& open, uint64_t frame, double seconds);
    bool Ready() const { return ready_; }

    // For tests and screenshots.
    enum Tab { TabInis, TabSettings, TabFunctions, TabWatches, TabPatches, TabHelp, TabNone };
    void Show(Tab tab) { wanted_ = tab; }
    void Search(const std::string& text);
    void Open(uint32_t function);
    void ShowSetting(const std::string& key);
    void SelectSetting(const std::string& key);
    void Watch(uint32_t function) { if (data_ && !Watching(function)) ToggleWatch(function); }
    void ScanPatches();
    bool Scanning() const { return scan_.valid(); }

    static void ApplyStyle(float scale);

private:
    struct Loaded {
        FunctionDatabase functions;
        SettingDatabase settings;
        std::vector<ClassTable> tables;
        std::vector<TableEntry> entries;     // sorted by function
        std::string error;
    };
    struct Rate {
        uint64_t calls = 0, frame = 0;
        double time = 0;
        float perSecond = 0, perFrame = 0;
        std::deque<float> history;
    };

    void CheckInis();
    void DrawInis();
    void DrawFinding(const Finding& f);
    void DrawSettings();
    void DrawSetting(const SettingInfo& s);
    void DrawReaders(const SettingInfo& s);
    void SaveCleaned();
    void SaveTestReport();
    void DrawFunctions();
    void DrawFunction(uint32_t f);
    void DrawFunctionList(const char* title, const char* empty, std::span<const uint32_t> list);
    void DrawWatches();
    void DrawPatches();
    void DrawHelp();
    void UpdateRates(uint64_t frame, double seconds);
    bool FunctionLink(uint32_t f, const char* id);
    void ToggleWatch(uint32_t f);
    bool Watching(uint32_t f) const { return rates_.contains(f); }

    GameLink& game_;
    std::future<std::unique_ptr<Loaded>> loading_;
    std::unique_ptr<Loaded> data_;
    bool ready_ = false;
    Tab wanted_ = TabNone;

    std::vector<IniSource> inis_;
    Report report_;
    bool showVerdict_[4] = { true, true, true, true };
    char iniFilter_[128] = {};
    int selectedFinding_ = -1;
    std::string status_;

    std::vector<const SettingInfo*> allSettings_;       // in order of section and name
    char settingFilter_[128] = {};
    bool onlyUsed_ = false;
    const SettingInfo* setting_ = nullptr;
    char tryValue_[64] = {};
    std::string settingStatus_;
    std::unordered_map<uint32_t, std::string> changed_; // offset -> value before the first change

    char search_[256] = {};
    std::string searched_;
    std::vector<uint32_t> results_;
    size_t resultCount_ = 0;
    uint32_t current_ = FunctionDatabase::npos;
    std::vector<uint32_t> back_, forward_;
    std::string functionStatus_;

    std::vector<WatchSample> samples_;
    std::unordered_map<uint32_t, Rate> rates_;

    struct Scan {
        std::vector<CodePatch> patches;
        std::vector<TableEntry> entries;
    };
    std::future<Scan> scan_;
    std::atomic<uint32_t> scanProgress_ = 0;
    std::vector<CodePatch> patches_;
    std::vector<std::pair<std::string, int>> owners_;
    std::string owner_;
    bool scanned_ = false;
    char patchFilter_[128] = {};
};

}  // namespace fo4
