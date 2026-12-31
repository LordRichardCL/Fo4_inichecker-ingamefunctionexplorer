#include "speed_test.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace fo4 {

// How far off an average of 8 differences can be, in units of its standard error: 95% and 99.9%, both ways.
// The second is for the long list of engine parts, where some would pass the first by luck.
static constexpr double kSure = 2.365, kVerySure = 5.408;

bool SpeedTest::UsesSecond(int block)
{
    int ones = 0;                          // 0110 1001 1001 0110: each pair has both values, and so has each half
    for (int b = block; b; b >>= 1)
        ones += b & 1;
    return ones & 1;
}

bool SpeedTest::Add(const PerfFrame& frame)
{
    // Pausing the game, loading or opening the window only makes the test wait.
    if (Done() || frame.ignore || frame.menu || frame.cost[StLoading].calls || frame.ms > 1000)
        return false;
    time_ += frame.ms / 1000;
    if (time_ > kSettle)
        frames_.push_back(frame);
    if (time_ < kSettle + kMeasure || frames_.size() < 10)
        return false;
    Finish();
    const bool before = UsesSecond(block_++);
    time_ = 0;
    frames_.clear();
    return Done() || UsesSecond(block_) != before;
}

void SpeedTest::Finish()
{
    // A stutter in one block would drown the difference, so frames that take twice as long as usual stay out.
    std::vector<float> sorted;
    for (const PerfFrame& f : frames_)
        sorted.push_back(f.ms);
    const auto middle = sorted.begin() + static_cast<std::ptrdiff_t>(sorted.size() / 2);
    std::nth_element(sorted.begin(), middle, sorted.end());
    const float limit = *middle * 2;
    Block& b = blocks_[static_cast<size_t>(block_)];
    for (const PerfFrame& f : frames_) {
        if (f.ms > limit)
            continue;
        ++b.frames;
        b.ms += f.ms;
        double known = 0;
        for (size_t i = 0; i < StCount; ++i) {
            b.main[i] += f.cost[i].ms;
            b.elsewhere[i] += f.cost[i].elsewhere;
            known += f.cost[i].ms;
        }
        b.work += known - f.cost[StPresent].ms;
    }
    const double n = std::max(1, b.frames);
    b.ms /= n, b.work /= n;
    for (size_t i = 0; i < StCount; ++i)
        b.main[i] /= n, b.elsewhere[i] /= n;
}

double SpeedTest::SecondsLeft() const { return Done() ? 0 : (kBlocks - block_) * (kSettle + kMeasure) - time_; }
double SpeedTest::Progress() const { return 1 - SecondsLeft() / (kBlocks * (kSettle + kMeasure)); }

SpeedTest::Difference SpeedTest::Compare(double Block::*value) const
{
    std::array<double, kBlocks> values;
    for (size_t i = 0; i < kBlocks; ++i)
        values[i] = blocks_[i].*value;
    return Compare(values, kSure);
}

SpeedTest::Difference SpeedTest::Compare(const std::array<double, kBlocks>& values, double factor) const
{
    Difference d;
    std::array<double, kPairs> changes;
    for (int p = 0; p < kPairs; ++p) {
        const bool swapped = UsesSecond(p * 2);
        const double a = values[static_cast<size_t>(p * 2 + swapped)], b = values[static_cast<size_t>(p * 2 + !swapped)];
        d.first += a / kPairs, d.second += b / kPairs;
        changes[static_cast<size_t>(p)] = b - a;
        d.change += (b - a) / kPairs;
    }
    double spread = 0;
    for (const double c : changes)
        spread += (c - d.change) * (c - d.change);
    d.margin = factor * std::sqrt(spread / (kPairs - 1) / kPairs);
    return d;
}

double SpeedTest::Waiting() const
{
    double wait = 0, all = 0;
    for (const Block& b : blocks_)
        wait += b.main[StPresent] * b.frames, all += b.ms * b.frames;
    return all > 0 ? wait / all : 0;
}

std::vector<SpeedTest::Part> SpeedTest::Parts() const
{
    std::vector<Part> parts;
    if (!Done())
        return parts;
    for (int i = 0; i < StCount; ++i)
        for (const bool elsewhere : { false, true }) {
            std::array<double, kBlocks> values;
            for (size_t b = 0; b < kBlocks; ++b)
                values[b] = (elsewhere ? blocks_[b].elsewhere : blocks_[b].main)[static_cast<size_t>(i)];
            if (const Difference d = Compare(values, kVerySure); d.Clear() && std::abs(d.change) >= 0.03)
                parts.push_back({ i, elsewhere, d });
        }
    std::sort(parts.begin(), parts.end(), [](const Part& a, const Part& b) { return std::abs(a.time.change) > std::abs(b.time.change); });
    return parts;
}

template <class... T>
static std::string Format(const char* format, T... values)
{
    char text[512];
    std::snprintf(text, sizeof text, format, values...);
    return text;
}

std::string SpeedTest::Verdict() const
{
    if (!Done())
        return "The test was stopped before it was finished.";
    const Difference frame = FrameTime(), work = Work();
    std::string text;
    // Less than one part in 200 can't be felt, however sure it is.
    const auto matters = [](const Difference& d) { return d.Clear() && std::abs(d.change) >= d.first * 0.005; };
    if (matters(frame)) {
        text = Format("%s is %s: %.1f fps instead of %.1f (%.2f ms per frame, give or take %.2f).", second.c_str(), frame.change < 0 ? "faster" : "slower",
                      1000 / frame.second, 1000 / frame.first, frame.change, frame.margin);
    } else {
        text = Format("No real difference in frame rate. If there is one, it's smaller than %.1f%%.",
                      100 * std::max(0.5 / 100, (std::abs(frame.change) + frame.margin) / std::max(0.001, frame.first)));
        if (matters(work))
            text += Format(" But the game itself needs %.2f ms %s per frame with %s.", std::abs(work.change), work.change < 0 ? "less" : "more", second.c_str());
        if (Waiting() > 0.2)
            text += Format(" The game spent %.0f%% of the time waiting for the graphics card%s. %s to see more.", Waiting() * 100,
                           syncOff ? " or a frame limit" : ", V-Sync or a frame limit", syncOff ? "If you use a frame limiter, turn it off" : "Turn off V-Sync and frame limits");
    }
    if (readersWatched && !readerCalls)
        text += " The game didn't look at this setting during the test, so any difference comes from something else. It's probably read when the game starts.";
    return text;
}

std::string SpeedTest::Report() const
{
    std::string text = date + "  " + setting + ": " + first + " against " + second + "\n" + Verdict() + "\n";
    if (!Done())
        return text;
    const Difference frame = FrameTime(), work = Work();
    text += Format("Frame time %.3f and %.3f ms, change %.3f +/- %.3f. The game's own work %.3f and %.3f ms, change %.3f +/- %.3f. Waiting %.0f%%.\n",
                   frame.first, frame.second, frame.change, frame.margin, work.first, work.second, work.change, work.margin, Waiting() * 100);
    text += Format("The code that reads it ran %llu times (%d of %d functions counted).\n", static_cast<unsigned long long>(readerCalls), readersWatched, readers);
    for (const Part& p : Parts())
        text += Format("\t%.3f ms (%.3f to %.3f): %s%s\n", p.time.change, p.time.first, p.time.second, StageLabel(p.stage), p.elsewhere ? " (other threads)" : "");
    text += "Blocks, ms per frame:";
    for (int i = 0; i < kBlocks; ++i)
        text += Format(" %c%.3f", UsesSecond(i) ? 'B' : 'A', blocks_[static_cast<size_t>(i)].ms);
    return text + "\n";
}

}  // namespace fo4
