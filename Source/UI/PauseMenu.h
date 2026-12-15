#pragma once

// UI/PauseMenu.h - the Esc pause bar's main list (left side bar) and the side bar geometry,
// apart from Application so the offscreen GUI tests can lay it out at any window size.
// The caller owns the state and acts on the returned choice.

#include <imgui.h>

namespace bhr::ui {

enum class PauseAction
{
    None, Resume, Adjust, RenderMode, Save, SaveAs, ScenarioFiles, Presets, KeyBindings, Overlays,
    ExitVR, ExitToMenu, ExitToDesktop,
};

struct PauseMenuView
{
    const char* resume      = "Resume";        // labels carry their key ("Resume  (Esc)")
    const char* adjust      = "Adjustments";
    const char* render      = "Render mode";
    const char* saveTooltip = "";
    bool renderDisabled = false;               // a job runs, or VR
    bool exitDisabled   = false;               // render locked
    bool vr             = false;               // "Exit VR" instead of "Exit to main menu"
};

// Draws the list into the current window and returns what was clicked. It does not scroll
// at 1280x720 up to 200 % scale: the buttons are 36 px (scaled) tall and shrink when the
// window is short; when even frame-high buttons do not fit, a compact layout pairs related
// buttons side by side, so Save and both exits stay on screen.
PauseAction DrawPauseMenuMain(const PauseMenuView& v);

// Side bar geometry: the pause bar is on the left (320 px), the adjustments on the right
// (440 px); never more than 90 % of the window width. `scale` is ui::Scale().
float SideBarWidth(bool left, float viewportWidth, float scale);
float StatusBarHeight(float scale);

} // namespace bhr::ui
