#pragma once

// App/State/WindowPacing.h - the desktop window's display state and the live frame limit.
// The window, timer and GUI backend objects themselves stay with the application.

#include <chrono>

namespace bhr {

struct WindowPacing
{
    bool fullscreen      = false;
    int  windowedRect[4] = {100, 100, 1920, 1080};   // x, y, w, h to return to
    bool startOnTop      = false;   // top-most while starting up, so the window is not left behind the launcher
    bool lockApplied     = false;   // window-resizable state currently applied (render lock)
    int  fpsCap          = 60;      // live frame limit, 0 = off (BHR_FPS_CAP, Options page)
    std::chrono::steady_clock::time_point lastFrameEnd = std::chrono::steady_clock::now();
};

} // namespace bhr
