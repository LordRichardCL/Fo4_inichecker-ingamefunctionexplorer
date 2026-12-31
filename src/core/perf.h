#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace fo4 {

// Parts of the engine that get timed. None takes more than twelve arguments, which the timing code depends on.
enum class StageKind : uint8_t { Work, Wait, Sign };   // Sign: only there to see what the player did
struct Stage {
    uint32_t offset, size;         // in the exe
    const char* function;
    const char* label;
    StageKind kind = StageKind::Work;
};
enum StageId : uint8_t {
    StFrame, StWorld, StAreaShift, StAttach, StAreaWait, StLoadCell, StDetach, StInterior, StVisibility, StScripts, StActors, StActor, StCombat,
    StPlayer, StStory, StPhysics, StPlants, StMenuOpen, StMenus, StPipItem, StPipRemove, StPipCompare, StWorkshop, StDraw, StDrawWorld,
    StPreRender, StTasks, StDelete, StGarbage, StSave, StSaveQueue, StFileWait, StRead, StTextureWait, StUnpack, StShaders, StWorkers,
    StWorkersEnd, StPipBoy, StLoading, StShot,
    StHooked,                      // how many of the above are functions
    StPresent = StHooked,          // handing the picture over; timed where the plugin already is
    StOutside,                     // what is left of the frame; worked out here
    StCount
};
extern const std::array<Stage, StCount> kStages;

struct StageCost {
    float ms = 0;                  // on the main thread, without other timed parts inside it
    float elsewhere = 0;           // the same for all other threads together
    uint32_t calls = 0;
};
struct PerfFrame {
    double time = 0;               // seconds since the recording started
    float ms = 0;
    std::array<StageCost, StCount> cost{};
    bool shaders = false;          // the engine's own note that it had to compile a shader
    bool menu = false;             // a menu that pauses the game is open
    bool ignore = false;           // our window is open, or the game isn't in front
};
struct Place {
    bool known = false, interior = false;
    uint32_t cell = 0;
    float x = 0, y = 0, z = 0;
};
struct Stutter {
    PerfFrame frame;
    float typical = 0;             // what a frame took just before
    int cause = -1;                // StageId
    bool elsewhere = false;        // the cause ran on another thread while the main one waited
    Place place;
};
struct CauseSum {
    int stage = -1;
    int count = 0;
    double lost = 0;               // ms above a normal frame
    float worst = 0;
};

class PerfRecording {
public:
    static constexpr size_t kMaxStutters = 400, kMaxFrames = 2'000'000;

    std::string title;             // date and time
    bool kept = false;             // false for the short ones that tests make
    std::vector<std::string> notes;
    int timers = 0, wanted = 0;    // how many functions are really timed, and how many should have been

    // Returns the stutter when this frame was one, so that the caller can add the place.
    Stutter* Add(const PerfFrame& frame);

    double Seconds() const { return seconds_; }                     // of play that counts
    size_t Frames() const { return times_.size(); }
    size_t Seen() const { return seen_; }                           // also the ones that don't count
    uint64_t Calls(int stage) const { return calls_[static_cast<size_t>(stage)]; }
    int StutterCount() const { return stutterCount_; }
    const std::vector<Stutter>& Stutters() const { return stutters_; }
    double LoadingSeconds() const { return loading_; }
    float Percentile(double part) const;                            // frame time in ms: 0.5 is the middle one, 0.99 a slow one
    float LowFps(double part) const;                                // average frame rate of the slowest part of all frames
    float AverageFps() const { return seconds_ > 0 ? static_cast<float>(static_cast<double>(times_.size()) / seconds_) : 0; }
    std::vector<CauseSum> Causes() const;                           // most lost time first
    StageCost Average(int stage) const;                             // per frame that counts; calls are per 100 frames
    std::string Report() const;

private:
    struct Total { double ms = 0, elsewhere = 0; float worst = 0; };
    struct Minute { int frames = 0, stutters = 0; double ms = 0; float worst = 0; };
    std::vector<float> times_;
    std::array<Total, StCount> total_{};
    std::array<uint64_t, StCount> calls_{};
    std::array<uint64_t, StCount> countedCalls_{};
    std::array<StageCost, StCount> usual_{};                        // running average of normal frames
    std::vector<Stutter> stutters_;                                 // the longest ones
    std::vector<Minute> minutes_;
    std::array<CauseSum, StCount> causes_{};
    std::array<float, 120> recent_{};
    size_t recentCount_ = 0, seen_ = 0;
    int stutterCount_ = 0;
    double seconds_ = 0, loading_ = 0;
};

const char* StageLabel(int stage);

// Which functions get a timer. If the game goes down while recording, the next session uses fewer.
enum class Timers : int { All = 0, MainLoop = 1, None = 2 };
bool HasTimer(int stage, Timers timers);

// One line per recording that stays when the game closes, to compare sessions with each other. That's the only way to
// judge a setting that the game reads when it starts.
struct HistoryRow {
    std::string title;
    double seconds = 0;
    float fps = 0, lowFps = 0, middle = 0;     // average, slowest 1%, frame time in ms
    int stutters = 0, plugins = 0;
    double lost = 0;                           // ms in stutters
    std::string changes;                       // settings that differ from the recording before
};
std::vector<HistoryRow> ParseHistory(std::string_view text);
std::string FormatHistory(const std::vector<HistoryRow>& rows);
// What differs between two lists of "name<tab>value" lines.
std::string DescribeChanges(std::string_view before, std::string_view after, size_t limit = 12);

// How the picture is tied to the screen. The game shows one every so many refreshes, and rounds that number up.
struct ScreenSync {
    bool known = false;
    double refresh = 0;            // per second
    int interval = 0;              // refreshes per picture; 0: V-Sync is off
    bool overridden = false;       // we turned it off for now
    double Limit() const { return known && interval > 0 ? refresh / interval : 0; }   // fps; 0: none
    bool Slow() const { return Limit() > 0 && Limit() < 58; }                         // below what the game was made for
};
std::string DescribeSync(const ScreenSync& sync);

struct PastRecording {
    std::string title;
    double seconds = 0;
    std::array<uint64_t, StCount> calls{};
};

}  // namespace fo4
