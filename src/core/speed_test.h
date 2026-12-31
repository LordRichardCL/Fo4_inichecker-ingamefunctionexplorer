#pragma once
#include "perf.h"

#include <array>
#include <string>
#include <vector>

namespace fo4 {

// Finds out whether one value of a setting is faster than another by switching between them while the game is played.
// Neighbouring blocks are compared with each other, and their order is mirrored, so slow changes such as the time of
// day or a warming graphics card cancel out.
class SpeedTest {
public:
    static constexpr int kPairs = 8, kBlocks = kPairs * 2;
    static constexpr double kSettle = 1.0, kMeasure = 4.0;     // seconds of play in each block

    std::string setting, first, second;                        // the values to compare, first being the current one
    std::string date;

    // Takes a finished frame. Returns true when the other value has to be set, or when the test is over.
    bool Add(const PerfFrame& frame);
    bool Second() const { return block_ < kBlocks && UsesSecond(block_); }   // which value belongs to the current block
    bool Done() const { return block_ >= kBlocks; }
    double Progress() const;                                   // 0 to 1
    double SecondsLeft() const;

    static bool UsesSecond(int block);

    struct Difference {
        double first = 0, second = 0;      // average ms per frame
        double change = 0;                 // second - first
        double margin = 0;                 // the change is this sure, 95 times out of 100
        bool Clear() const { return change > margin || change < -margin; }
    };
    struct Part { int stage; bool elsewhere; Difference time; };
    Difference FrameTime() const { return Compare(&Block::ms); }
    Difference Work() const { return Compare(&Block::work); }  // without waiting for the graphics card or a frame limit
    double Waiting() const;                                    // the share of all time spent on that wait, 0 to 1
    std::vector<Part> Parts() const;                           // parts of the engine that clearly changed, biggest first
    std::string Verdict() const;                               // one or two sentences
    std::string Report() const;

    uint64_t readerCalls = 0;              // how often the code that reads the setting ran during the test
    int readersWatched = 0, readers = 0;
    bool syncOff = false;                  // V-Sync was turned off for the test

private:
    struct Block {
        double ms = 0, work = 0;
        std::array<double, StCount> main{}, elsewhere{};
        int frames = 0;
    };
    Difference Compare(double Block::*value) const;
    Difference Compare(const std::array<double, kBlocks>& values, double factor) const;
    void Finish();

    int block_ = 0;
    double time_ = 0;                      // in this block, only counting frames that count
    std::vector<PerfFrame> frames_;        // measured ones of this block
    std::array<Block, kBlocks> blocks_{};
};

}  // namespace fo4
