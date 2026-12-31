#pragma once
#include <windows.h>
#include <dxgi.h>

#include <functional>
#include <string>

namespace fo4::overlay {

struct Options {
    int toggleKey = VK_F7, recordKey = VK_F8;
    float fontSize = 0;            // 0: chosen from the screen size
    std::function<void(float scale)> style;
    std::function<void()> record;                 // recordKey was pressed
    std::function<void()> closing;                // the game's window is going away
    std::function<std::string()> banner;          // a line to show while the window is closed; empty for none
    std::function<void(const std::string&)> drawBanner;
    std::function<void(bool& open, uint64_t frame, double seconds)> draw;
};

// Draws on top of what this swap chain shows, and takes keyboard and mouse while open.
bool Attach(IDXGISwapChain* swapChain, HWND window, Options options);
bool IsOpen();
bool WasAway();                    // whether the game lost the focus since the last call. It stops drawing frames then
int Interval();                    // what the game last asked for when showing a picture; -1: nothing yet
void NoSync(bool on);              // shows every picture at once, whatever the game asks for
bool SyncIgnored();

}  // namespace fo4::overlay
