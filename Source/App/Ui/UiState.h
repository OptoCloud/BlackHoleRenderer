#pragma once

// App/Ui/UiState.h - state of the app's GUI: the main menu's choices, the render mode's
// step.

#include <string>
#include <vector>

namespace bhr {

// Render mode (R): set up, trace, grade.
enum class StudioStep { Setup, Rendering, Post };

// Main-menu pages.
enum class MenuPage { Home, New, Load, Options, Controls, RenderJob, VR };

// What the main menu has selected, and the path fields of the menu and the pause menu.
struct StartupUI
{
    int  kind = 0;                  // 0 preset, 1 last session, 2 scenario file
    int  preset = 0;
    std::string file;               // kind 2
    std::vector<std::string> recents;
    bool hasLastSession = false;
    int  display = 0;               // index into the window-size list
    char loadPath[512] = "";
    char savePath[512] = "scenarios/my_scenario.json";
    char stillOut[512] = "";
    std::string status;
};

} // namespace bhr
