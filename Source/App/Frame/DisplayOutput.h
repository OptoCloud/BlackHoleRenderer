#pragma once

// App/Frame/DisplayOutput.h - the desktop window's output mode while the app runs: about once
// a second (and at once when the setting or VR changes) the window's monitor is queried
// (Platform/DisplayInfo), ChooseOutputMode picks the swapchain pair from the setting, the
// monitor and the surface's list, and a changed result that holds for two polls
// (OutputModeHysteresis) is handed to the renderer, which recreates the swapchain. VR forces
// the 8-bit path (the headset compositor is SDR). Scripted and headless runs never call this.

#include "App/State/DisplaySettings.h"

namespace bhr {

class Renderer;
class Window;

struct DisplayOutputCtx
{
    Renderer&              renderer;
    DisplayOutputState&    state;
    const DisplaySettings& settings;   // the GUI's; the environment overrides win (ReadDisplayEnv, once)
    const Window&          window;
    bool                   vrActive;
    double                 now;        // glfwGetTime seconds
};

// Once per frame, before the frame's BeginFrame.
void UpdateDisplayOutput(const DisplayOutputCtx& c);

// The settings in effect after the environment overrides (BHR_HDR, BHR_PAPER_WHITE,
// BHR_PEAK_NITS), and whether a variable overrides the mode (the GUI then shows it).
[[nodiscard]] DisplaySettings EffectiveDisplaySettings(const DisplaySettings& s);
[[nodiscard]] bool DisplayModeFromEnv();

} // namespace bhr
