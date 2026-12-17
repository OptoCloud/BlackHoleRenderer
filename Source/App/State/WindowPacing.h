#pragma once

// App/State/WindowPacing.h - the desktop window's display state and the live frame limit.
// The window, timer and GUI backend objects themselves stay with the application.

#include <array>
#include <chrono>
#include <cstddef>
#include <optional>
#include <string>

namespace bhr {

// A window's place on the desktop, in screen coordinates.
struct WindowRect
{
    int x = 100, y = 100, w = 1920, h = 1080;
};

struct WindowPacing
{
    bool       fullscreen = false;
    WindowRect windowed;              // where full screen returns to
    bool       startOnTop = false;      // top-most while starting up, so the window is not left behind the launcher
    bool       lockApplied = false;     // window-resizable state currently applied (render lock)
    int        fpsCap = 60;             // live frame limit, 0 = off (BHR_FPS_CAP, Options page)
    bool       paceFarSky = true;       // reduce sustained GPU load in the desktop far tier
    double     skyMs = 0.0;             // smoothed GPU cost, reset outside moving sky frames
    std::chrono::steady_clock::time_point lastFrameEnd = std::chrono::steady_clock::now();
};

// Live desktop frame period in seconds. Pass zero when no far sky was drawn.
[[nodiscard]] double FramePeriod(WindowPacing& pacing, bool uncapped, double farSkyMs);

// The window as the settings file left it (window.fullscreen, window.width, window.height).
// Interactive sessions start in borderless full screen until the user leaves it.
struct SavedWindow
{
    bool fullscreen = true;
    int  width = 0, height = 0;           // the windowed size; 0 = none saved
};

// The window's saved state, read before the renderer exists (the start-up screen is already
// in the right mode). A missing or malformed file gives the defaults.
[[nodiscard]] SavedWindow ReadSavedWindow(const std::string& settingsPath);

struct WindowSize { int width = 0, height = 0; };
struct WindowStart
{
    bool                      fullscreen = true;
    std::optional<WindowSize> size;       // the windowed size to restore, if any
};

// What the window starts as: BHR_WINDOWED=1 (`windowedEnv`) keeps it windowed and a size
// from --size / BHR_SIZE (`sizeGiven`) beats the saved one; both are for this run only.
[[nodiscard]] WindowStart DecideWindowStart(const SavedWindow& saved, bool windowedEnv, bool sizeGiven);

// The Options page's frame limit presets (0 = off); any other cap (BHR_FPS_CAP, a hand edit)
// is shown as an extra "Custom (N fps)" entry at index kFrameLimits.size().
inline constexpr std::array<int, 5> kFrameLimits = {0, 30, 60, 120, 240};
[[nodiscard]] std::size_t FrameLimitIndex(int cap);
[[nodiscard]] std::string FrameLimitLabel(std::size_t index, int cap);

} // namespace bhr
