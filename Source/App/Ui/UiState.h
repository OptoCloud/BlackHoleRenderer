#pragma once

// App/Ui/UiState.h - state of the app's GUI: the main menu's choices, the render mode's
// step, the HUD and the side panel.

#include "UI/UiKit.h"
#include "UI/CabinPose.h"

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace bhr {

// A fixed text buffer for an ImGui input field, and one filled with an initial text
// (truncated, always terminated).
template <std::size_t N>
using TextBuf = std::array<char, N>;
template <std::size_t N>
constexpr TextBuf<N> MakeTextBuf(std::string_view text)
{
    TextBuf<N> b{};
    for (std::size_t i = 0; i < text.size() && i + 1 < N; ++i)
        b[i] = text[i];
    return b;
}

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

// The HUD (App/Ui/Hud.cpp and the painters next to it).
struct HudState
{
    CabinPose   cabin;
    bool        showCabin = false;
    bool        showCorner  = true;     // corner HUD while flying
    bool        showCockpit = true;    // cockpit overlay (H)
    bool        showStats   = false;    // frame counter and graphs (F3)
    int         distUnit    = 0;        // units::Dist (0 = Auto)
    int         speedUnit   = 0;        // units::Speed (0 = Auto)
    double      hintUntil   = 0.0;      // the key hint is bright until this time
    bool        wasTracing  = false;    // full-render progress bookkeeping
    double      lastProgress = 0.0;
    double      traceStart  = 0.0;
    double      doneAt      = -100.0;
    std::string toast;                  // short message, shown until toastUntil
    double      toastUntil  = 0.0;
    ui::History frameMs{240};           // frame time history, ms
    ui::History traceMs{240};           // GPU trace time per frame, ms
};

// The docked side panel (App/Ui/SidePanel.cpp).
struct SidePanelState
{
    float       anim    = 0.0f;         // 0 = hidden, 1 = fully open
    float       widthPx = 0.0f;         // visible width of the right panel this frame
    char        filter[64] = "";        // search text
    std::string page = "Renderer";      // the page shown when nothing is searched
};

// The shell's own pages: which main-menu page shows, and where render mode is.
struct ShellUiState
{
    MenuPage    menuPage   = MenuPage::Home;
    StudioStep  studioStep = StudioStep::Setup;
    std::string studioStatus;
};

// File fields that are not part of a scenario panel: the scene mesh import.
struct FilesUiState
{
    TextBuf<512> meshPath{};
    std::string meshStatus;
};

// The Timeline group's file fields (App/Ui/TimelineUi.cpp and the main menu's render-job page).
struct TimelineUiState
{
    TextBuf<512> path    = MakeTextBuf<512>("timeline.json");
    TextBuf<512> seqDir  = MakeTextBuf<512>("frames");   // sequence output directory
    TextBuf<128> seqName = MakeTextBuf<128>("shot");     // sequence file prefix
    bool        seqSkipExisting = true;
    std::string status;
};

} // namespace bhr
