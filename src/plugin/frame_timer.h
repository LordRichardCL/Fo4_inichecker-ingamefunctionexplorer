#pragma once
#include "../core/perf.h"
#include "call_counter.h"

#include <functional>
#include <string>

namespace fo4::frame_timer {

// Times the engine functions in kStages. A wrapper around each one notes when it starts and ends, on any thread.
struct Setup {
    uint64_t base = 0;             // of the exe
    uint32_t mainThread = 0;       // until Main::OnIdle shows which one it is
    std::function<void(PerfFrame&)> describe;               // fills in the menu, shader and ignore marks
    std::function<Place()> place;
    std::function<void(const PerfFrame&)> each;             // after every frame
    std::function<bool(uint32_t offset)> allowed;           // whether a function really starts there
    std::function<bool()> leaving;                          // whether the game is about to quit
    std::function<void()> leave;                            // called once then, on the main thread; may call Stop
    std::function<void(const PerfRecording&)> save;         // now and then, and at the end; may take its time
    Timers timers = Timers::All;
    std::vector<std::string> notes;
};

bool Start(CallCounters& hooks, Setup setup, const std::string& title, std::string& error);
void Stop(CallCounters& hooks);
bool Running();
PerfRecording Result();            // a copy of the current recording, or the last one
std::vector<PastRecording> Past();                          // all of this session that were meant to be kept
struct Progress { double seconds = 0; int stutters = 0; };
Progress Now();

// Around the call that hands the picture to Windows.
void PresentBegins(int64_t& slot);
void PresentEnds(int64_t& slot);

}  // namespace fo4::frame_timer
