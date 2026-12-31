#include "frame_timer.h"

#include "log.h"

#include <windows.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <thread>

namespace fo4::frame_timer {

namespace {

constexpr int kDeepest = 24;
struct Open {
    int stage;
    const void* frame;             // where on the stack its wrapper is
    int64_t start, inside;         // inside: time of the timed functions it called
};
struct Stack {
    int depth;
    Open open[kDeepest];
};
thread_local constinit Stack t_stack{};

struct Shared { std::atomic<int64_t> ticks; std::atomic<uint32_t> calls; };

std::atomic<bool> g_running;
std::atomic<uint32_t> g_mainThread;
std::atomic<bool> g_frameTimed;                // frames start with Main::OnIdle, not with the picture
Shared g_other[StCount];
int64_t g_mainTicks[StCount];                  // only used by the main thread
uint32_t g_mainCalls[StCount];
int64_t g_frameStart, g_started, g_saved;
double g_unit = 1;                             // ticks per ms

std::mutex g_lock;
PerfRecording g_recording;
std::vector<PastRecording> g_past;             // finished ones
Setup g_setup;

int64_t Ticks()
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

void Save(bool wait)
{
    if (!g_setup.save)
        return;
    // Two can be on their way at once, and the older one must not end up on top.
    static std::mutex one;
    static uint64_t written, last;
    std::thread writer([copy = g_recording, save = g_setup.save, number = ++last] {
        std::scoped_lock hold(one);
        if (number > written)
            written = number, save(copy);
    });
    if (wait)
        writer.join();
    else
        writer.detach();
}

PastRecording Summary(const PerfRecording& r)
{
    PastRecording p{ r.title, r.Seconds(), {} };
    for (int i = 0; i < StCount; ++i)
        p.calls[static_cast<size_t>(i)] = r.Calls(i);
    return p;
}

void EndFrame(int64_t now)
{
    PerfFrame frame;
    for (size_t i = 0; i < StCount; ++i) {
        frame.cost[i].ms = static_cast<float>(static_cast<double>(g_mainTicks[i]) / g_unit);
        frame.cost[i].elsewhere = static_cast<float>(static_cast<double>(g_other[i].ticks.exchange(0)) / g_unit);
        frame.cost[i].calls = g_mainCalls[i] + g_other[i].calls.exchange(0);
        g_mainTicks[i] = 0;
        g_mainCalls[i] = 0;
    }
    const int64_t start = g_frameStart;
    g_frameStart = now;
    if (!start)
        return;                                // the first one began before the recording did
    frame.ms = static_cast<float>(static_cast<double>(now - start) / g_unit);
    std::scoped_lock hold(g_lock);
    frame.time = static_cast<double>(now - g_started) / g_unit / 1000;
    if (g_setup.describe)
        g_setup.describe(frame);
    if (Stutter* stutter = g_recording.Add(frame); stutter && g_setup.place)
        stutter->place = g_setup.place();
    if (g_setup.each)
        g_setup.each(frame);
    if (static_cast<double>(now - g_saved) / g_unit > (g_saved == g_started ? 10000 : 30000)) {   // what a crash can lose at most
        g_saved = now;
        Save(false);
    }
}

void Enter(int stage, int64_t* slot)
{
    Stack& s = t_stack;
    // Leave out calls that ended by an exception instead of a return: their place on the stack is free again.
    while (s.depth && s.open[s.depth - 1].frame <= slot)
        --s.depth;
    *slot = -1;
    if (!g_running || s.depth >= kDeepest)
        return;
    const int64_t now = Ticks();
    if (stage == StFrame) {
        g_mainThread = GetCurrentThreadId();
        EndFrame(now);
    }
    *slot = s.depth;
    s.open[s.depth++] = { stage, slot, now, 0 };
}

void Exit(int stage, int64_t* slot)
{
    Stack& s = t_stack;
    const int64_t at = *slot;
    if (at < 0 || at >= s.depth || s.open[at].frame != slot || s.open[at].stage != stage)
        return;
    s.depth = static_cast<int>(at);
    const int64_t time = Ticks() - s.open[at].start, own = time - s.open[at].inside;
    if (at > 0)
        s.open[at - 1].inside += time;
    if (GetCurrentThreadId() == g_mainThread) {
        g_mainTicks[stage] += own;
        ++g_mainCalls[stage];
    } else {
        g_other[stage].ticks += own;
        ++g_other[stage].calls;
    }
    // Choosing Quit only makes the main loop end after this frame. No message tells anyone.
    if (stage == StFrame && g_running && g_setup.leaving && g_setup.leave && g_setup.leaving())
        g_setup.leave();
}

// ---- The wrappers ---------------------------------------------------------------------------------------------------
// The game is built with whole-program optimisation, so a caller may count on registers that a normal function could
// change. The wrappers therefore keep all of them, both on the way in and on the way out. They have a stack frame that
// Windows knows about, so crash loggers and exceptions can look through them.

// Arguments beyond the fourth are on the stack, where the wrapper's own frame would hide them. It passes on eight of
// them, whether they exist or not: reading a little more of the caller's stack does no harm.
constexpr size_t kWrapper = 1024, kPage = 0x10000;
constexpr uint32_t kStackArguments = 0x20, kSaved = 0x60, kSavedFloats = 0xA0, kSlot = 0x100, kFrame = 0x108;
struct Links { void* enter; void* exit; void* original[StCount]; };
uint8_t* g_code;                               // kPage of code, then kPage of data
Links* g_links;

int WriteWrapper(uint8_t* to, int stage)
{
    int at = 0;
    const auto put = [&](std::initializer_list<int> bytes) { for (const int b : bytes) to[at++] = static_cast<uint8_t>(b); };
    const auto number = [&](uint32_t n) { std::memcpy(to + at, &n, 4), at += 4; };
    const auto callThrough = [&](void* const* pointer) {
        put({ 0xFF, 0x15 });
        number(static_cast<uint32_t>(reinterpret_cast<const uint8_t*>(pointer) - (to + at + 4)));
    };
    const auto registers = [&](bool save) {
        const int plain[] = { 0, 1, 2, 8, 9, 10, 11 };       // rax rcx rdx r8 r9 r10 r11
        for (int i = 0; i < 7; ++i)
            put({ plain[i] >= 8 ? 0x4C : 0x48, save ? 0x89 : 0x8B, 0x84 | (plain[i] & 7) << 3, 0x24 }), number(kSaved + static_cast<uint32_t>(i) * 8);
        for (int i = 0; i < 6; ++i) {                         // xmm0 to xmm5
            put({ 0x0F, save ? 0x29 : 0x28, 0x84 | i << 3, 0x24 });
            number(kSavedFloats + static_cast<uint32_t>(i) * 16);
        }
    };
    const auto note = [&](void* const* function) {
        put({ 0xB9 }), number(static_cast<uint32_t>(stage));  // mov ecx, stage
        put({ 0x48, 0x8D, 0x94, 0x24 }), number(kSlot);       // lea rdx, [rsp + slot]
        callThrough(function);
    };
    put({ 0x48, 0x81, 0xEC }), number(kFrame);                // sub rsp, frame
    registers(true);
    for (uint32_t i = 0; i < 8; ++i) {
        put({ 0x48, 0x8B, 0x84, 0x24 }), number(kFrame + 8 + kStackArguments + i * 8);   // mov rax, [caller's]
        put({ 0x48, 0x89, 0x84, 0x24 }), number(kStackArguments + i * 8);                // mov [ours], rax
    }
    note(&g_links->enter);
    registers(false);
    callThrough(&g_links->original[stage]);
    registers(true);
    note(&g_links->exit);
    registers(false);
    put({ 0x48, 0x81, 0xC4 }), number(kFrame);                // add rsp, frame
    put({ 0xC3 });
    return at;
}

bool MakeWrappers()
{
    if (g_code)
        return true;
    uint8_t* memory = static_cast<uint8_t*>(VirtualAlloc(nullptr, kPage * 2, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!memory)
        return false;
    g_links = reinterpret_cast<Links*>(memory + kPage);
    g_links->enter = reinterpret_cast<void*>(&Enter);
    g_links->exit = reinterpret_cast<void*>(&Exit);
    // Unwind information: the first 7 bytes take kFrame bytes of stack, nothing else.
    const uint8_t unwind[] = { 1, 7, 2, 0, 7, 0x01, static_cast<uint8_t>(kFrame / 8), 0 };
    const uint32_t unwindAt = kWrapper * StCount, tableAt = unwindAt + 16;
    std::memcpy(memory + unwindAt, unwind, sizeof unwind);
    auto* table = reinterpret_cast<RUNTIME_FUNCTION*>(memory + tableAt);
    for (int i = 0; i < StHooked; ++i) {
        const uint32_t start = static_cast<uint32_t>(i) * static_cast<uint32_t>(kWrapper);
        std::memset(memory + start, 0xCC, kWrapper);
        const int size = WriteWrapper(memory + start, i);
        table[i].BeginAddress = start;
        table[i].EndAddress = start + static_cast<uint32_t>(size);
        table[i].UnwindData = unwindAt;
    }
    DWORD old;
    VirtualProtect(memory, kPage, PAGE_EXECUTE_READ, &old);
    FlushInstructionCache(GetCurrentProcess(), memory, kPage);
    RtlAddFunctionTable(table, StHooked, reinterpret_cast<DWORD64>(memory));
    g_code = memory;
    return true;
}

}  // namespace

bool Start(CallCounters& hooks, Setup setup, const std::string& title, std::string& error)
{
    if (g_running)
        return true;
    if (!MakeWrappers()) {
        error = "Out of memory.";
        return false;
    }
    LARGE_INTEGER unit;
    QueryPerformanceFrequency(&unit);
    g_unit = static_cast<double>(unit.QuadPart) / 1000;

    PerfRecording fresh;
    fresh.title = title;
    fresh.kept = static_cast<bool>(setup.save);
    fresh.notes = setup.notes;
    const uint64_t base = setup.base;
    bool frames = false;
    Log("Recording: adding timers");           // first, so the log shows it if the game doesn't survive
    for (int i = 0; i < StHooked; ++i) {
        const Stage& stage = kStages[static_cast<size_t>(i)];
        std::string why;
        if (!HasTimer(i, setup.timers))
            continue;
        ++fresh.wanted;
        if (setup.allowed && !setup.allowed(stage.offset)) {
            fresh.notes.push_back("not timed: " + std::string(stage.label) + " [" + stage.function + "]. The game has no function that starts there.");
            continue;
        }
        if (hooks.Wrap(base + stage.offset, stage.size, g_code + static_cast<size_t>(i) * kWrapper, &g_links->original[i], why)) {
            ++fresh.timers;
            frames |= i == StFrame;
        } else {
            fresh.notes.push_back("not timed: " + std::string(stage.label) + " [" + stage.function + "]. " + why);
        }
    }
    {
        std::scoped_lock hold(g_lock);
        g_setup = std::move(setup);
        g_recording = std::move(fresh);
        g_frameTimed = frames;
        g_mainThread = g_setup.mainThread;
        for (size_t i = 0; i < StCount; ++i) {
            g_mainTicks[i] = 0, g_mainCalls[i] = 0;
            g_other[i].ticks = 0, g_other[i].calls = 0;
        }
        g_frameStart = 0;
        g_started = g_saved = Ticks();
        if (!frames)
            g_recording.notes.push_back("Frames are measured from picture to picture, so parts can count for the frame after.");
    }
    if (!hooks.Apply(error)) {
        for (const Stage& stage : kStages)
            if (stage.offset)
                hooks.Unwrap(base + stage.offset);
        std::string ignored;
        hooks.Apply(ignored);
        // Frame times alone are still worth having.
        std::scoped_lock hold(g_lock);
        g_recording.timers = 0;
        g_frameTimed = false;
        g_recording.notes.push_back("The timers could not be added (" + error + "), so only the frames are timed.");
        error.clear();
    }
    g_running = true;
    {
        std::scoped_lock hold(g_lock);
        Log("Recording started with " + std::to_string(g_recording.timers) + " of " + std::to_string(g_recording.wanted) + " timers.");
        for (const std::string& note : g_recording.notes)
            Log("  " + note);
    }
    return true;
}

void Stop(CallCounters& hooks)
{
    if (!g_running.exchange(false))
        return;
    uint64_t base;
    {
        std::scoped_lock hold(g_lock);
        base = g_setup.base;
    }
    for (const Stage& stage : kStages)
        if (stage.offset)
            hooks.Unwrap(base + stage.offset);
    std::string error;
    if (!hooks.Apply(error))
        Log("Some timers could not be removed: " + error);
    std::scoped_lock hold(g_lock);
    Log("Recording stopped. " + std::to_string(g_recording.Seen()) + " frames, " + std::to_string(g_recording.StutterCount()) + " stutters.");
    if (g_setup.save)
        g_past.push_back(Summary(g_recording));
    Save(true);
}

std::vector<PastRecording> Past()
{
    std::scoped_lock hold(g_lock);
    std::vector<PastRecording> all = g_past;
    if (g_running && g_setup.save)
        all.push_back(Summary(g_recording));
    return all;
}

bool Running() { return g_running; }

PerfRecording Result()
{
    std::scoped_lock hold(g_lock);
    return g_recording;
}

Progress Now()
{
    std::scoped_lock hold(g_lock);
    return { static_cast<double>(Ticks() - g_started) / g_unit / 1000, g_recording.StutterCount() };
}

void PresentBegins(int64_t& slot)
{
    slot = -1;
    if (g_running)
        Enter(StPresent, &slot);
}

void PresentEnds(int64_t& slot)
{
    Exit(StPresent, &slot);
    if (g_running && !g_frameTimed && GetCurrentThreadId() == g_mainThread)
        EndFrame(Ticks());
}

}  // namespace fo4::frame_timer
