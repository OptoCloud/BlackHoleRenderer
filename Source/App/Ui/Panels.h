#pragma once

// App/Ui/Panels.h - the GUI panels as free functions. Each takes the frame's snapshot
// (App/Ui/UiView.h), the state structs it edits, and the command queue for anything else
// (App/Ui/UiCommands.h). No Vulkan, GLFW or Application here.

#include "App/State/ModeState.h"
#include "App/State/SettingRanges.h"

#include <cstddef>

namespace bhr {

struct UiView;
struct Gui;
struct HudState;
struct FilesUiState;
struct WindowPacing;
struct GuiTexture;
struct ShellUiState;
struct StartupUI;
struct DesktopInput;
class  KeyBindings;
struct SidePanelState;
struct TimelineUiState;
struct JobRunner;
struct PostState;
struct TimelinePlayer;
struct BlackHoleParams;
class  FlightModel;
class  Timeline;
class  UiCommands;
struct PreviewSettings;
struct PictureExportSettings;
struct FarTierState;
struct Scene;
struct SkyUIState;
struct VrSettings;
struct VrGovernor;
namespace shell { struct State; }
namespace universe { class NearStarField; }

// ---- HUD (App/Ui/Hud.cpp, CornerHud.cpp, Cockpit.cpp) ----
// The HUD's render-state line ("PREVIEW", "FINAL 42 %", "JOB 12.0 %", ...). Returns whether
// a full render is tracing.
bool RenderStateText(const UiView& v, char* buf, std::size_t n, bool job);
void DrawStatusBar(const UiView& v, const HudState& hud);           // menu open / job running
void DrawRenderProgressHud(const UiView& v, const HudState& hud);   // full render: progress, then a clean picture
void DrawCornerHud(const UiView& v, const HudState& hud);           // layout B: flying in a realtime view
void DrawCockpit(const UiView& v, const HudState& hud, const FlightModel& flight);   // layout D: optional, H

// Everything drawn over the view in the current state (App/Ui/Hud.cpp).
void DrawHud(const UiView& view, HudState& hud, const shell::State& shellState, const SidePanelState& panel,
             const Timeline& timeline, TimelinePlayer& player, const FlightModel& flight, UiCommands& cmds);

// ---- Timeline (App/Ui/TimelineUi.cpp) ----
// The playback strip (layout A, small) while a timeline plays.
void DrawPlaybackOverlay(const UiView& v, const HudState& hud, const Timeline& timeline, const TimelinePlayer& player);
// The dock (layout C): transport and a scrubber along the bottom while the menu is open.
void DrawTimelineDock(const UiView& v, const SidePanelState& panel, const Timeline& timeline, TimelinePlayer& player,
                      UiCommands& cmds);
// The Timeline group: keys, playback, file, sequence render.
void DrawTimelinePanel(const UiView& v, Timeline& timeline, TimelinePlayer& player, TimelineUiState& tui, PostState& post,
                       const ModeState& mode, JobRunner& jobs, const BlackHoleParams& body, UiCommands& cmds);

// ---- Pause menu (App/Ui/PauseScreens.cpp) ----
// The key bindings editor (menus); a press it took is not also an app key.
void DrawKeybindsEditor(KeyBindings& binds, DesktopInput& input);
// Contents of the side bar while paused (Esc): session actions, then the submenus.
void DrawPauseMenu(const UiView& v, shell::State& shellState, StartupUI& startup, HudState& hud, KeyBindings& binds,
                   DesktopInput& input, UiCommands& cmds);
// A pause submenu's body: 1 scenario files (save, load, recent), 2 presets, 3 overlays.
void DrawScenarioPanel(const UiView& v, int part, StartupUI& startup, HudState& hud, const KeyBindings& binds, UiCommands& cmds);

// ---- Side panel (App/Ui/SidePanel.cpp) ----
// The docked side bar (Menu state): the pause menu (drawn whole, then false) or the
// adjustments' header, search box and page row (true: draw the groups, then EndSidePanel).
bool BeginSidePanel(const UiView& view, SidePanelState& panel, shell::State& shellState, StartupUI& startup, HudState& hud,
                    KeyBindings& binds, DesktopInput& input, UiCommands& cmds);
void EndSidePanel();
// One collapsible inspector group, filtered by the search box; pages: "A|B|C", shown on any.
bool BeginPanelGroup(const SidePanelState& panel, const char* name, const char* pages = nullptr);
void EndPanelGroup();
// This page is showing (or a search lists everything).
bool PageIs(const SidePanelState& panel, const char* name);

// The Black Hole group (pages Black Hole, Disk, Objects, Sky, Camera) over the traced body
// (App/Ui/BodyPanel.cpp). Every edit restarts the trace (the app compares the parameters).
void DrawBlackHoleGroup(const UiView& view, const SidePanelState& panel, BlackHoleParams& p, FilesUiState& files, UiCommands& cmds);

// ---- Main menu (App/Ui/MainMenu.cpp) ----
// What the main menu edits: its own fields and the options it shows.
struct MainMenuRefs
{
    StartupUI&        startup;
    ShellUiState&     shellUi;
    TimelineUiState&  timelineUi;
    HudState&         hud;
    JobRunner&        jobs;
    WindowPacing&     pacing;
    FullQuality&      fullQuality;
    BlackHoleParams&  body;
    KeyBindings&      binds;
    DesktopInput&     input;
    const GuiTexture& menuBg;
};
// Nothing is traced while it shows: a still background, the title, the pages.
void DrawMainMenu(const UiView& v, const MainMenuRefs& s, UiCommands& cmds);

// ---- Render mode (App/Ui/RenderStudio.cpp) ----
// Set up, trace and grade a full-quality render. modeIn is read, fullQuality edited.
void DrawRenderStudio(const UiView& v, ShellUiState& shellUi, const ModeState& modeIn, FullQuality& fullQuality, JobRunner& jobs,
                      BlackHoleParams& p, StartupUI& startup, const HudState& hud, PostState& post, PreviewSettings& preview,
                      UiCommands& cmds);

// ---- The grade (App/Ui/PostPanels.cpp) ----
// Every post control on post.settings; true on a change (post.dirty set, PostEdited pushed).
bool DrawPostSettingsControls(const UiView& v, PostState& post, UiCommands& cmds);
// Render mode's CPU grade of the finished frame.
void DrawPostProcessPanel(const UiView& v, PostState& post, UiCommands& cmds);
// The "Post FX" group: the per-frame GPU grade (preview and VR), not the CPU export grade.
void DrawLivePostPanel(const UiView& v, PostState& post, UiCommands& cmds);
// The output dither (Renderer page, render mode next to the exposure); true on a change.
bool DitherSlider(float& strength);

// ---- Export (App/Ui/ExportUi.cpp) ----
// The display picture's format, colour space and HDR levels; with screenshotOptions also
// the HDR-output switch of F12. True on a change (the settings are kept valid).
bool DrawPictureExportControls(PictureExportSettings& s, bool screenshotOptions);

// ---- Inspector groups (App/Ui/Inspector.cpp, SkyPanel.cpp, VrPanel.cpp) ----
// Renderer: render mode, quick render, the preview's knobs, distance tiers, the lock, job budgets.
void DrawRendererGroup(const UiView& v, ModeState& mode, PreviewSettings& preview, const FarTierState& farTier,
                       JobRunner& jobs, UiCommands& cmds);
// Flight: thrusters, gravity, HUD units, and the nearest generated stars (Fly to).
void DrawFlightGroup(const UiView& v, FlightModel& flight, HudState& hud, const Scene& scene,
                     const BlackHoleParams& body, const universe::NearStarField& stars, UiCommands& cmds);
// Camera: the pose around the traced body, the timeline sample's telemetry, copy pose.
void DrawCameraGroup(const UiView& v, const Scene& scene, const BlackHoleParams& body, const Timeline& timeline,
                     const TimelinePlayer& player);
// Stats: frame time and the GPU passes.
void DrawStatsGroup(const UiView& v);
// Sky: the source layout, file rows, recent files, the load error.
void DrawSkyPanel(SkyUIState& sky, UiCommands& cmds);
// VR (only with a headset): readouts, the governor's floors, the rig and the in-headset panel.
void DrawVrPanel(const UiView& v, VrSettings& vr, VrGovernor& gov, PostState& post, UiCommands& cmds);

// ---- The GUI's top level (App/Ui/Inspector.cpp) ----
// The GUI's own state and every application state struct the panels edit or read, built by
// the application once per frame.
struct GuiRefs
{
    Gui&                gui;      // the GUI's own state (App/Ui/Gui.h)
    shell::State&       shell;
    DesktopInput&       input;
    WindowPacing&       pacing;
    JobRunner&          jobs;
    ModeState&          mode;
    PostState&          post;
    PreviewSettings&    preview;
    const FarTierState& farTier;
    Timeline&           timeline;
    TimelinePlayer&     player;
    FlightModel&        flight;
    const Scene&        scene;
    BlackHoleParams&    body;     // the traced body
    const universe::NearStarField& stars;
    VrSettings&         vr;
    VrGovernor&         vrGov;
};
// Which panels draw in which state: the main menu, render mode, or the HUD and the side panel.
void DrawGui(const UiView& v, const GuiRefs& g, UiCommands& cmds);

// Frame counter and graphs (F3).
void DrawStatsOverlay(const UiView& v, const HudState& hud);

// ---- Job controls (App/Ui/JobControls.cpp) ----
// The controls several panels repeat (main menu options, render job page, render mode, the
// Renderer group, the job overlay). True when the value changed.
bool GpuShareSlider(const char* label, JobRunner& jobs);
bool BudgetSlider(const char* label, double& ms, ValueRange r);
bool QualityCombo(const char* label, FullQuality& q, const char* draftName = "Draft (1 ray per pixel)",
                  const char* finalName = "Final (supersampled)");
// Render size of a job: the window size, or an offscreen size of its own.
void DrawJobSizeControl(JobRunner& jobs);
// The running job's progress (and the headless start-up line); Cancel finishes the job.
void DrawJobOverlay(const UiView& v, JobRunner& jobs, UiCommands& cmds);

} // namespace bhr
