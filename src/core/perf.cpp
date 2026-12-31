#include "perf.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <functional>
#include <map>

namespace fo4 {

const std::array<Stage, StCount> kStages = { {
    { 0x0D38E60, 2416, "Main::OnIdle", "Game code that isn't timed separately" },
    { 0x0D3BF50, 453, "Main::StartOfFrameUpdate", "Start of the frame" },
    { 0x00F5D60, 2081, "TES::HandleQueuedLoadedAreaShift", "Moving into a new area" },
    { 0x01D38E0, 672, "GridCellArray::PerformQueuedCellAttachDetach", "Adding and removing cells around you" },
    { 0x0392500, 1502, "ExteriorCellLoader::WaitForTasks", "Waiting for a new area to load" },
    { 0x0113B30, 507, "TES::LoadCell", "Loading a cell" },
    { 0x03BFE60, 2305, "TESObjectCELL::Detach", "Removing a cell behind you" },
    { 0x00F7D50, 1261, "TES::LoadInterior", "Loading an interior" },
    { 0x27AF6C0, 1213, "BSPrecomputedVisibility::MultiCellVisibilityData::Update", "Precombined visibility data" },
    { 0x1372150, 601, "GameVM::Update", "Papyrus scripts" },
    { 0x0F0C0D0, 386, "ProcessLists::RunActorUpdates", "NPC updates, handing out the work" },
    { 0x0F0BD00, 970, "ProcessLists::RunActorUpdate", "NPC updates" },
    { 0x1084740, 405, "CombatManager::UpdateMainThread", "Combat" },
    { 0x0D39E40, 494, "Main::OnIdle_UpdatePlayer", "Player" },
    { 0x07ED610, 197, "BGSStoryEventManager::ProcessEvents", "Quest events" },
    { 0x1D6EC00, 2982, "bhkWorld::Update", "Physics" },
    { 0x0D3A5A0, 1040, "Main::OnIdle_UpdateVegetationCollisions", "Moving plants aside" },
    { 0x2042430, 4333, "UI::ProcessMessages", "Opening and closing menus" },
    { 0x2043530, 619, "UI::AdvanceMenus", "Menus and HUD" },
    { 0x0C10B60, 1067, "PipboyInventoryData::RepopulateItem", "Pip-Boy: rebuilding an item" },
    { 0x0C11300, 1390, "PipboyInventoryData::RemoveItem", "Pip-Boy: removing an item" },
    { 0x0C0F980, 800, "PipboyInventoryData::PopulateComparisonInfoForSection", "Pip-Boy: comparing items" },
    { 0x01EF4E0, 14136, "Workshop::Update", "Workshop mode" },
    { 0x0D38700, 991, "Main::Swap", "Drawing: end of the frame" },
    { 0x0D3CBE0, 542, "Main::DrawWorld_And_UI", "Drawing the world and menus" },
    { 0x0D3D590, 1657, "Main::DrawWorld_PreRender", "Drawing: shadows and preparation" },
    { 0x0D57FA0, 399, "TaskQueueInterface::ProcessQueues", "Queued tasks" },
    { 0x0D24480, 282, "DeferredDeleter::Update", "Deleting objects" },
    { 0x1BA5950, 503, "NiObjectGarbage::Update", "Freeing models" },
    { 0x0CDE4F0, 1262, "BGSSaveLoadGame::SaveGame", "Saving the game" },
    { 0x0CF14C0, 1003, "BGSSaveLoadManager::UpdateQueuedTasks", "Loading a save, or preparing to save" },
    { 0x1B6E600, 348, "BSResource::EntryDBBaseUtil::WaitForEntry", "Waiting for a model or animation file" },
    { 0x1B70ED0, 358, "BSResource::Archive2::ReaderStream::StandardRead", "Reading from archives" },
    { 0x1CBB510, 362, "BSTextureStreamer::Manager::WaitForStreamedHandle", "Waiting for a texture" },
    { 0x0132500, 566, "TESFile::DecompressCurrentForm", "Unpacking plugin records" },
    { 0x1D120F0, 1257, "BSShader file loading", "Loading shaders" },
    { 0x1B63210, 44, "WaitForSingleObject wrapper", "Waiting for other threads", StageKind::Wait },
    { 0x0CBCFA0, 44, "JobListManager, end of the frame", "Waiting for other threads to finish the frame", StageKind::Wait },
    { 0x0B93C80, 118, "PipboyMenu::AdvanceMovie", "Pip-Boy open", StageKind::Sign },
    { 0x1297120, 1563, "LoadingMenu::AdvanceMovie", "Loading screen", StageKind::Sign },
    { 0x047E380, 138, "TESObjectREFR::PlayWeaponFireSounds", "Weapon fired", StageKind::Sign },
    { 0, 0, "IDXGISwapChain::Present", "Graphics card, V-Sync or frame limit", StageKind::Wait },
    { 0, 0, "not in any timed function", "Outside the game's main loop", StageKind::Wait },
} };

const char* StageLabel(int stage) { return stage >= 0 && stage < StCount ? kStages[static_cast<size_t>(stage)].label : "Unknown"; }

bool HasTimer(int stage, Timers timers)
{
    if (stage < 0 || stage >= StHooked || timers == Timers::None)
        return false;
    if (timers == Timers::All)
        return true;
    switch (stage) {               // these run often, or on several threads at once
    case StActor: case StPipItem: case StPipRemove: case StPipCompare: case StFileWait: case StRead: case StTextureWait:
    case StUnpack: case StShaders: case StWorkers: case StWorkersEnd: case StShot:
        return false;
    default:
        return true;
    }
}

static size_t U(int i) { return static_cast<size_t>(i); }

Stutter* PerfRecording::Add(const PerfFrame& measured)
{
    PerfFrame frame = measured;
    float known = 0;
    for (const StageCost& c : frame.cost)
        known += c.ms;
    frame.cost[StOutside] = { std::max(0.f, frame.ms - known), 0, 0 };
    ++seen_;
    for (size_t i = 0; i < StCount; ++i)
        calls_[i] += frame.cost[i].calls;
    if (frame.ignore)
        return nullptr;
    const auto& cost = frame.cost;
    if (cost[StLoading].calls || cost[StInterior].calls || frame.ms > 10000) {   // a wait that everyone expects
        loading_ += frame.ms / 1000;
        return nullptr;
    }

    float typical = 0;
    if (const size_t count = std::min(recentCount_, recent_.size()); count >= 30) {
        std::array<float, 120> sorted = recent_;
        const auto middle = sorted.begin() + static_cast<std::ptrdiff_t>(count / 2);
        std::nth_element(sorted.begin(), middle, sorted.begin() + static_cast<std::ptrdiff_t>(count));
        typical = *middle;
    }
    recent_[recentCount_++ % recent_.size()] = frame.ms;
    if (times_.size() < kMaxFrames)
        times_.push_back(frame.ms);
    seconds_ += frame.ms / 1000;
    const size_t minute = static_cast<size_t>(std::clamp(frame.time / 60, 0., 1440.));
    if (minutes_.size() <= minute)
        minutes_.resize(minute + 1);
    Minute& m = minutes_[minute];
    ++m.frames;
    m.ms += frame.ms;
    m.worst = std::max(m.worst, frame.ms);
    for (size_t i = 0; i < StCount; ++i) {
        total_[i].ms += cost[i].ms;
        total_[i].elsewhere += cost[i].elsewhere;
        total_[i].worst = std::max(total_[i].worst, std::max(cost[i].ms, cost[i].elsewhere));
        countedCalls_[i] += cost[i].calls;
    }

    const bool stutter = typical > 0 && frame.ms >= typical * 2 && frame.ms >= typical + 10;
    if (!stutter) {
        const float weight = std::max(0.02f, 1.f / static_cast<float>(std::min<size_t>(times_.size(), 50)));
        for (size_t i = 0; i < StCount; ++i) {
            usual_[i].ms += (cost[i].ms - usual_[i].ms) * weight;
            usual_[i].elsewhere += (cost[i].elsewhere - usual_[i].elsewhere) * weight;
        }
        return nullptr;
    }

    // The part that grew the most compared with normal frames.
    int main = StFrame, other = -1;
    float mainExtra = -1, otherExtra = 0;
    for (int i = 0; i < StCount; ++i) {
        if (const float extra = cost[U(i)].ms - usual_[U(i)].ms; extra > mainExtra)
            mainExtra = extra, main = i;
        if (const float extra = cost[U(i)].elsewhere - usual_[U(i)].elsewhere; i != StFrame && kStages[U(i)].kind == StageKind::Work && extra > otherExtra)
            otherExtra = extra, other = i;
    }
    Stutter s{ frame, typical, main, false, {} };
    // Waiting isn't a cause. Whatever kept the other threads busy for most of that time is.
    if ((main == StWorkers || main == StWorkersEnd || main == StFrame || main == StOutside) && other >= 0 && otherExtra > mainExtra * 0.4f)
        s.cause = other, s.elsewhere = true;
    ++stutterCount_;
    ++m.stutters;
    CauseSum& sum = causes_[U(s.cause)];
    sum.stage = s.cause;
    ++sum.count;
    sum.lost += frame.ms - typical;
    sum.worst = std::max(sum.worst, frame.ms);
    if (stutters_.size() < kMaxStutters) {
        stutters_.push_back(s);
        return &stutters_.back();
    }
    const auto shortest = std::min_element(stutters_.begin(), stutters_.end(), [](const Stutter& a, const Stutter& b) { return a.frame.ms < b.frame.ms; });
    if (shortest->frame.ms >= frame.ms)
        return nullptr;
    *shortest = s;
    return &*shortest;
}

float PerfRecording::Percentile(double part) const
{
    if (times_.empty())
        return 0;
    std::vector<float> sorted = times_;
    const auto at = sorted.begin() + static_cast<std::ptrdiff_t>(static_cast<double>(sorted.size() - 1) * part);
    std::nth_element(sorted.begin(), at, sorted.end());
    return *at;
}

float PerfRecording::LowFps(double part) const
{
    if (times_.empty())
        return 0;
    std::vector<float> sorted = times_;
    const size_t count = std::max<size_t>(1, static_cast<size_t>(static_cast<double>(sorted.size()) * part));
    std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(count - 1), sorted.end(), std::greater<>());
    double sum = 0;
    for (size_t i = 0; i < count; ++i)
        sum += sorted[i];
    return sum > 0 ? static_cast<float>(1000.0 * static_cast<double>(count) / sum) : 0;
}

std::vector<CauseSum> PerfRecording::Causes() const
{
    std::vector<CauseSum> list;
    for (const CauseSum& c : causes_)
        if (c.count)
            list.push_back(c);
    std::sort(list.begin(), list.end(), [](const CauseSum& a, const CauseSum& b) { return a.lost > b.lost; });
    return list;
}

StageCost PerfRecording::Average(int stage) const
{
    if (times_.empty())
        return {};
    const double frames = static_cast<double>(times_.size());
    const Total& t = total_[U(stage)];
    return { static_cast<float>(t.ms / frames), static_cast<float>(t.elsewhere / frames),
             static_cast<uint32_t>(static_cast<double>(countedCalls_[U(stage)]) * 100 / frames + 0.5) };
}

#ifdef __GNUC__
__attribute__((format(printf, 1, 2)))
#endif
static std::string Format(const char* format, ...)
{
    char text[1024];
    va_list list;
    va_start(list, format);
    std::vsnprintf(text, sizeof text, format, list);
    va_end(list);
    return text;
}

static std::string Clock(double seconds)
{
    const int s = static_cast<int>(seconds);
    return Format("%d:%02d", s / 60, s % 60);
}

std::string PerfRecording::Report() const
{
    std::string text = "Performance recording " + title + "\n";
    text += Format("Play that counts: %s, %zu frames. Loading: %.0f s. All frames seen: %zu. Functions timed: %d of %d.\n",
                   Clock(seconds_).c_str(), times_.size(), loading_, seen_, timers, static_cast<int>(StHooked));
    for (const std::string& note : notes)
        text += "Note: " + note + "\n";
    if (times_.empty())
        return text + "Nothing was recorded while the game was in front and this mod's window was closed.\n";
    text += Format("Average %.1f fps. Slowest 1%%: %.1f fps. Slowest 0.1%%: %.1f fps. Frame time: middle %.2f ms, 95%% %.2f ms, 99%% %.2f ms, longest %.1f ms.\n",
                   AverageFps(), LowFps(0.01), LowFps(0.001), Percentile(0.5), Percentile(0.95), Percentile(0.99), Percentile(1));

    text += Format("\nStutters: %d (a frame that takes at least twice as long as the ones before it, and 10 ms longer)\n", stutterCount_);
    text += "count\tlost ms\tworst ms\tcause\n";
    for (const CauseSum& c : Causes())
        text += Format("%d\t%.0f\t%.0f\t%s [%s]\n", c.count, c.lost, c.worst, StageLabel(c.stage), kStages[U(c.stage)].function);

    text += "\nWhere the time goes, average per frame\nmain ms\tother threads ms\tcalls per 100 frames\tlongest ms\tpart\n";
    std::string unused;
    for (int i = 0; i < StCount; ++i) {
        const StageCost a = Average(i);
        if (!calls_[U(i)] && i != StOutside) {
            unused += std::string(unused.empty() ? "" : ", ") + kStages[U(i)].function;
            continue;
        }
        text += Format("%.3f\t%.3f\t%u\t%.1f\t%s [%s]\n", a.ms, a.elsewhere, a.calls, total_[U(i)].worst, StageLabel(i), kStages[U(i)].function);
    }

    if (!unused.empty())
        text += "Never ran: " + unused + "\n";

    text += "\nMinute by minute\nminute\tfps\tlongest ms\tstutters\n";
    for (size_t i = 0; i < minutes_.size(); ++i)
        if (const Minute& m = minutes_[i]; m.frames)
            text += Format("%zu\t%.1f\t%.0f\t%d\n", i + 1, 1000.0 * m.frames / m.ms, m.worst, m.stutters);

    text += "\nStutters one by one (the longest ones, in order of time)\n";
    std::vector<const Stutter*> order;
    for (const Stutter& s : stutters_)
        order.push_back(&s);
    std::sort(order.begin(), order.end(), [](const Stutter* a, const Stutter* b) { return a->frame.time < b->frame.time; });
    for (const Stutter* s : order) {
        const PerfFrame& f = s->frame;
        text += Format("%s\t%.1f ms instead of %.1f\t%s%s%s%s", Clock(f.time).c_str(), f.ms, s->typical, StageLabel(s->cause),
                       s->elsewhere ? " (other thread)" : "", f.shaders ? ", new shader" : "", f.menu ? ", in a menu" : "");
        if (s->place.known)
            text += Format("\t%s %08X at %.0f, %.0f, %.0f", s->place.interior ? "interior" : "cell", s->place.cell, s->place.x, s->place.y, s->place.z);
        text += "\n";
        std::array<int, StCount> parts;
        for (int i = 0; i < StCount; ++i)
            parts[U(i)] = i;
        const auto size = [&](int i) { return std::max(f.cost[U(i)].ms, f.cost[U(i)].elsewhere); };
        std::sort(parts.begin(), parts.end(), [&](int a, int b) { return size(a) > size(b); });
        for (size_t i = 0; i < 6 && size(parts[i]) >= 0.5f; ++i) {
            const StageCost& c = f.cost[U(parts[i])];
            text += Format("\t\t%.1f main, %.1f other, %u calls: %s\n", c.ms, c.elsewhere, c.calls, StageLabel(parts[i]));
        }
    }
    return text;
}

std::vector<HistoryRow> ParseHistory(std::string_view text)
{
    std::vector<HistoryRow> rows;
    while (!text.empty()) {
        const size_t end = std::min(text.find('\n'), text.size());
        const std::string line(text.substr(0, end));
        text.remove_prefix(std::min(end + 1, text.size()));
        HistoryRow r;
        char title[32] = {};
        int length = 0;
        if (std::sscanf(line.c_str(), "%31[^\t]\t%lf\t%f\t%f\t%f\t%d\t%lf\t%d\t%n", title, &r.seconds, &r.fps, &r.lowFps, &r.middle, &r.stutters, &r.lost,
                        &r.plugins, &length) < 8)
            continue;
        r.title = title;
        r.changes = length ? line.substr(static_cast<size_t>(length)) : std::string();
        while (!r.changes.empty() && r.changes.back() == '\r')
            r.changes.pop_back();
        rows.push_back(std::move(r));
    }
    return rows;
}

std::string FormatHistory(const std::vector<HistoryRow>& rows)
{
    std::string text = "# recording\tseconds\tfps\tslowest 1% fps\tmiddle frame ms\tstutters\tms lost in stutters\tactive plugins\tsettings changed since the one before\n";
    for (const HistoryRow& r : rows)
        text += r.title + Format("\t%.0f\t%.1f\t%.1f\t%.2f\t%d\t%.0f\t%d\t", r.seconds, r.fps, r.lowFps, r.middle, r.stutters, r.lost, r.plugins) + r.changes + "\n";
    return text;
}

std::string DescribeChanges(std::string_view before, std::string_view after, size_t limit)
{
    const auto read = [](std::string_view text) {
        std::map<std::string, std::string, std::less<>> values;
        while (!text.empty()) {
            const size_t end = std::min(text.find('\n'), text.size());
            const std::string_view line = text.substr(0, end);
            if (const size_t tab = line.find('\t'); tab != std::string_view::npos)
                values.emplace(line.substr(0, tab), line.substr(tab + 1));
            text.remove_prefix(std::min(end + 1, text.size()));
        }
        return values;
    };
    const auto old = read(before), now = read(after);
    std::string text;
    size_t count = 0;
    for (const auto& [name, value] : now)
        if (const auto was = old.find(name); was != old.end() && was->second != value && ++count <= limit)
            text += (count > 1 ? "; " : "") + name + " " + was->second + " > " + value;
    if (count > limit)
        text += "; and " + std::to_string(count - limit) + " more";
    return text;
}

std::string DescribeSync(const ScreenSync& sync)
{
    if (!sync.known)
        return "Not known yet.";
    if (sync.overridden)
        return "V-Sync is off until you turn it back on or quit.";
    if (sync.interval <= 0)
        return "V-Sync is off. Above 125 fps the game itself runs too fast, so keep a frame limit in your graphics driver.";
    std::string text = Format("V-Sync holds the game at %.4g fps", std::round(sync.Limit() * 10) / 10);
    if (!sync.Slow())
        return text + ".";
    text += Format(". Your screen refreshes %.0f times a second", sync.refresh);
    if (sync.interval > 1)
        text += Format(", and the game shows a new picture only on every %s one", sync.interval == 2 ? "second" : sync.interval == 3 ? "third" : sync.interval == 4 ? "fourth" : (std::to_string(sync.interval) + "th").c_str());
    text += ". ";
    if (const int better = static_cast<int>(sync.refresh / 60) * 60; better >= 60)
        text += Format("For 60 fps, set the screen to %d Hz, or ", better);
    else
        text += "To change that, ";
    return text + "put iPresentInterval=0 under [Display] in Fallout4Prefs.ini and limit the frame rate to 60 in your graphics driver.";
}

}  // namespace fo4
