#pragma once

#include "Renderer/BootProgress.h"
#include "Platform/Window.h"
#include "Platform/Timer.h"
#include "Renderer/Renderer.h"
#include "Scene/Camera.h"
#include "FlatSpace/SkyRenderer.h"
#include "BlackHole/BlackHoleRenderer.h"
#include "BlackHole/TileRenderer.h"
#include "Progressive/SparseRenderer.h"
#include "UI/ImGuiBackend.h"
#include "UI/UiKit.h"
#include "PostProcessBackend/CpuPostProcessBackend.h"
#include "VR/VRSystem.h"
#include "PostProcessGpu/GpuPostChain.h"
#include "PostProcessCore/PostEffects.h"
#include "Timeline.h"
#include "FarTier.h"
#include "UniverseNav.h"
#include "NearStarStream.h"
#include "FlightModel.h"
#include "KeyBindings.h"
#include "Units.h"
#include "UserSettings.h"
#include "UiShell.h"

#include <array>
#include <chrono>
#include <functional>
#include <string>
#include <vector>

namespace bhr {

class Application
{
public:
    // hiddenWindow: create the window hidden and unfocused and never show it (headless jobs
    // and BHR_SHOT runs without --show-window). Jobs then trace without presenting.
    explicit Application(bool hiddenWindow = false);
    ~Application();

    void Run();

    // Head-mounted display mode, chosen before Run(). SteamVR falls back to the
    // desktop when no runtime/headset is found; Simulated needs neither (a fake
    // stereo headset, for testing the VR path). Also settable with BHR_VR=1|sim.
    enum class VRRequest { Off, SteamVR, Simulated };
    void RequestVR(VRRequest request) { m_vrRequest = request; }

    // Headless render, chosen before Run(): the job starts right after
    // Init, the window shows only the progress overlay, input is ignored and the
    // app exits when the job ends (GetExitCode: 0 ok, 2 failed).
    struct HeadlessRequest
    {
        enum class Kind { None, Still, Sequence } kind = Kind::None;
        std::string out;              // still: .exr path; sequence: output directory
        std::string timeline;         // sequence: required; still: optional pose source
        std::string name = "frame";   // sequence file prefix
        double      time = 0.0;       // still + timeline: time to pose at
        bool        draft = false;    // fp64 draft quality (1 ray/pixel)
        double      duty = 1.0;       // GPU duty cycle (headless default: full speed)
        double      budgetMs = 0.0;   // per-submission trace budget, 0 = default
        unsigned    width = 0;        // --size: OFFSCREEN render size (0 = the window size)
        unsigned    height = 0;
    };
    void RequestHeadless(const HeadlessRequest& r) { m_headless = r; }
    int  GetExitCode() const { return m_exitCode; }
    // Go straight into the render (no start-up screen). Also BHR_NOSTARTUP=1.
    void SkipStartup() { m_skipStartup = true; }
    // Set when the GUI asked to enter or leave VR: main() re-creates the application
    // with RelaunchRequest() (VR must be chosen before Vulkan starts).
    bool      WantsRelaunch() const { return m_relaunch; }
    VRRequest RelaunchRequest() const { return m_relaunchVR; }

    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

private:
    enum class RenderMode : int
    {
        SkyOnly     = 0,
        Progressive = 1,
        Full        = 2,   // full-quality single-pass render
    };

    enum class SkyLayout : int
    {
        Procedural      = 0,
        Equirectangular = 1,
        CubeFaces       = 2,
        MergedCube      = 3,
    };

    void Init();
    void InitSparseRenderer();
    void InitTileRenderer();
    void MainLoop();
    // sceneChanged=false: called for a swapchain recreation. When the size did not
    // change (minimize/restore) the traced frame is kept.
    void HandleResize(bool sceneChanged = true);
    void ProcessInput();
    void DrawUI();
    void Shutdown();

    // "Sky" tab: layout dropdown, path field(s), Load button,
    // recent-files dropdown, error banner on load failure.
    // Each Reload* tears down the current
    // SkyRenderer's GPU resources and rebuilds them, then refreshes every
    // descriptor set that references the cubemap (Renderer's own SkyTrace
    // pass, plus SparseRenderer/TileRenderer via HandleResize, which already
    // rewrites their sky descriptor as part of its normal resize path).
    void DrawSkyPanel();
    void DrawSkyFileRow(char* buf, size_t bufSize, const std::vector<std::string>& recent, const char* hint,
                        void (Application::*reload)(const std::string&));
    void DrawPostProcessPanel();
    // The one reload path the four below share; `load` builds the cubemap (empty = the
    // procedural sky). False when it threw (the procedural sky is then in place).
    bool ReloadSky(const std::function<void()>& load, const std::string& what);
    void ReloadSkyProcedural();
    // Import a triangle mesh (.obj/.gltf/.glb) as the scene object. Returns "" or an error.
    std::string LoadSceneMesh(const std::string& path);
    void ReloadSkyEquirect(const std::string& path);
    void ReloadSkyCubeFaces(const std::array<std::string, 6>& facePaths);
    void ReloadSkyMergedCube(const std::string& path);

    bool CameraChanged(const CameraData& camData);

    // ---- Distance tiers: when the hole stops mattering to the picture (App/FarTier.h) ----
    void UpdateFarTier(double fovY, uint32_t heightPx, double aspect);
    double FarFeatureRadius() const;    // disk / star / object reach around the hole
    // Sky-only tier: the unresolved disk (and star / object) as one point of light. Its
    // flux is measured by tracing a small probe image of the hole region (32x32) and
    // scaled by 1/d^2 between probes.
    void UpdateFarPoint(double fovY, uint32_t heightPx);
    SparseRenderer::InitInfo MakeSparseInfo(VkExtent2D extent, VkImage out, VkImageView outView);
    TileRenderer::InitInfo   MakeTileInfo(VkExtent2D extent);   // the full renderer, drawing into the storage image
    // Unloaded tier: the preview tracer's per-pixel targets are shrunk to 1x1 (freed).
    void SetTracerUnloaded(bool unloaded);
    bool   m_tracerUnloaded = false;
    SparseRenderer m_farProbe;
    Image  m_farProbeHdr;
    bool   m_farProbeReady  = false;
    DVec3  m_farFlux        {0.0};      // flux measured at m_farFluxDist (radiance x sr)
    double m_farFluxDist    = 0.0;
    DVec3  m_farFluxDir     {0.0};      // hole -> camera direction at the probe
    GpuBlackHole m_farFluxBh{};         // the parameters it was measured with
    double m_farFluxTime    = -1e9;
    FarTierState m_far;
    bool   m_farCull       = true;      // use the tiers (off = always trace)
    float  m_farPixels     = 1.0f;      // tolerance N, pixels
    int    m_previewSteps  = 384;       // step budget of the realtime preview
    // Effective mode after resolving Auto. Picks Tiled when the camera has
    // been still for a while, Progressive otherwise.
    RenderMode EffectiveMode() const;

    // Every data channel of the finished trace into one multi-layer EXR (jobs, render mode).
    bool WriteCaptureExr(const std::string& path, const std::string& metadata);
    double m_lastReadbackMs = 0.0;   // last WriteCaptureExr: GPU readback, then EXR write
    double m_lastSaveMs     = 0.0;
    // Build the human-readable metadata block embedded in each screenshot:
    // exposure, bloom, black-hole params, and the camera pose.
    std::string BuildScreenshotMetadata() const;   // MetadataJson() as text
    nlohmann::json MetadataJson() const;

    // ---- VR (ApplicationVR.cpp) -------------------------------------------
    // In VR the frame is: wait for the compositor's pose -> trace each eye with
    // its own SparseRenderer (the fast preview path; the banded full-quality
    // tile render cannot hold a headset frame rate) -> blit to the per-eye
    // submit images -> desktop mirror + UI -> hand the eyes to the compositor.
    void InitVR();
    void ApplyVREnvOverrides();   // BHR_VR_* overrides; beat saved settings
    void ShutdownVR();
    // Re-point the per-eye renderers at the current sky / mesh / BH resources.
    void RefreshVRRenderers();
    // One VR frame. Returns false when the app should exit.
    bool RenderVRFrame(long frameNo);
    // Frame-rate governor: picks the render scale + sample density for the next
    // frame from the last frame's duration so the headset never drops below
    // kVRMinFps (and aims for m_vrTargetFps).
    void UpdateVRQuality();
    CameraData BuildVREyeCamera(int eye, VkExtent2D activeExtent) const;
    void RecenterVR();
    void DrawVRPanel();
    // The "Post FX" tab in VR: the per-frame GPU grade (GpuPostChain), not the CPU export grade.
    void DrawVRPostPanel();
    SparseRenderer::InitInfo MakeVREyeInfo(int eye);
    // Hand controllers: fly the rig, toggle the menu, recenter, and point at the
    // in-headset panel (the ray becomes the GUI mouse). Runs once per VR frame.
    void UpdateVRControls();
    // In-headset panel: this frame's GUI drawn into its own image and handed to the
    // SteamVR overlay (HUD while flying, a menu panel fixed in the room otherwise).
    void RenderVRPanel(VkCommandBuffer cmd, VkExtent2D window);
    void SubmitVRPanel();

    // ---- GUI shell (ApplicationUI.cpp) ------------------------
    // Startup: the main menu. Nothing is traced; only the menu presents.
    // Fly:     control mode. No panel; the camera takes input; HUD overlays.
    // Menu:    Escape from Fly. Side panel open, cursor free; the render keeps
    //          updating live and the free-fly camera takes no input.
    // Render:  render mode (R). A full-quality render is set up, traced and graded
    //          here; everything that would change the picture is locked until it is left.
    using UiState = shell::UiState;     // App/UiShell.h: the states, keys and visibility rules
    enum class StudioStep { Setup, Rendering, Post };
    enum class MenuPage { Home, New, Load, Options, Controls, RenderJob, VR };
    void SetUiState(UiState s);
    void DrawMainMenu();
    void DrawHud();
    void DrawStatusBar();           // menu open / job running
    bool RenderStateText(char* buf, size_t n, bool job) const;   // HUD render-state line; true = tracing
    void DrawCornerHud();           // layout B: on while flying in a realtime view
    void DrawRenderProgressHud();   // full render: progress while tracing, then a clean picture
    void DrawCockpit();             // layout D: optional, H
    void DrawPlaybackOverlay();     // layout A (small): while a timeline plays
    void DrawTimelineDock();        // layout C: transport + scrubber, menu open
    void DrawStatsOverlay();
    void HudValues(double& rOverM, double& altOverM, double& latDeg) const;
    // Display units (Units.h, chosen on the Options page).
    units::Value HudDist(double inM) const;
    units::Value HudSpeed(double inC) const;
    // Timeline transport (the Timeline group and the dock).
    void TogglePlayback();          // play / pause; from the end it starts over
    void StopPlayback();            // stop at 0 and show it
    void SeekTimeline(double t);    // pause at t and show it
    bool BeginPanelGroup(const char* name, const char* pages = nullptr);   // pages: "A|B|C", shown on any of them
    bool PageIs(const char* name) const;      // this page is showing (or a search lists everything)   // collapsible inspector group, filtered by the search box
    void EndPanelGroup();
    bool BeginSidePanel();          // false while the panel is fully hidden
    void EndSidePanel();
    void DrawScenarioPanel(int part);   // 1 files (save, load, recent), 2 presets, 3 overlays
    void EnterRenderStudio();
    void ExitRenderStudio();
    void StartStudioRender();
    void StopStudioRender();        // back to the realtime preview, render size restored
    void DrawRenderStudio();
    GpuPostContext PostContext();
    bool SaveShownView(const std::string& path, const std::string& metadata);   // what the GPU post chains are built with
    void InitLivePost();            // GPU post FX for the realtime preview
    // Fast screenshot (F12): what is on screen right now, written at once. No full render.
    void QuickScreenshot();

    // ---- Key bindings (user/keybinds.json) ---------------------------------
    using Action = bhr::Action;     // App/KeyBindings.h
    ImGuiKey Key(Action a) const { return m_binds.Key(a); }
    void DrawKeybindsEditor();      // the editor, and bookkeeping for a press it took
    void ToggleFullscreen();        // borderless full screen on the window's monitor, and back
    bool m_fullscreen = false;
    bool m_startOnTop = false;      // top-most while starting up, so the window is not left behind the launcher
    int  m_windowedRect[4] = {100, 100, 1920, 1080};   // x, y, w, h to return to
    float m_rollRate = 60.0f;       // free-fly roll, degrees per second

    // ---- Flight mode (opt-in): thruster-like input; gravity on the ship is a second opt-in ----
    // Keys push the ship instead of moving it, so speed and spin persist. Units: lengths in
    // the scene's units (GM/c^2 for mass 1), speeds in c, m_flight.timeRate of ship time per
    // real second. With m_flight.gravity the ship is a unit-mass body on a timelike geodesic of
    // the hole (Physics/Particle.h) and thrust changes its momentum.
    FlightModel m_flight;           // settings + ship state (App/FlightModel.h)
    UniverseNav m_nav;              // the camera's tiered, exact position (App/UniverseNav.h)
    double      m_navScale = 0.0;   // metres per world unit the nav was configured with
    int         m_fpsCap = 60;                  // live frame limit, 0 = off (BHR_FPS_CAP, Options page)
    std::chrono::steady_clock::time_point m_lastFrameEnd = std::chrono::steady_clock::now();
    void LimitFrameRate();
    bool        m_nearStarsOn = true;   // BHR_NO_NEAR_STARS=1 turns the generated near stars off
    NearStarStream m_nearStars;     // generated stars around the camera, for the starfield shaders
    void SyncNav();                 // nav follows the camera when something else moved it
    void DrawBootFrame(const boot::Step& step);   // start-up shader-build progress
    void FlyToStar(const universe::NearStarInfo& star);   // stop beside a generated star, facing it
    void DrawNearestStars();        // the TAB panel's list of the nearest stars
    void UpdateUniverseNav();       // per frame: sync, and hand the starfield its observer
    void UpdateFlight(double dt, const bool* keys, double mouseDx, double mouseDy, double rollDir, bool brake,
                      const DVec3* analogDir = nullptr);
    void SetFlightMode(bool on);
    void StopShip();                // zero speed and spin
    double FlightSpeed() const;     // speed seen by the local non-rotating observer, c
    bool FlightActive() const { return m_flight.on && m_camera.GetMode() == CameraMode::FreeFly; }
    bool   m_flightBlendHeld = false;   // cameraVelocityBlend is being held at 1 by flight mode
    float  m_flightPrevBlend = 0.0f;
    // Attitude shown by the HUD in the chosen reference (degrees, roll in radians).
    void HudAttitude(double& pitchDeg, double& rollRad, double& headingDeg) const;
    // The headset's view axes in the world (VR): the HUD is read relative to where the head looks.
    bool VrHeadBasis(DVec3& fwd, DVec3& right, DVec3& up) const;
    void LevelShip();
    // Settings that are not part of a scenario (user/settings.json).
    // Robust to missing, old, unknown and out-of-range values (App/UserSettings.h); saved on
    // every change (debounced, AutosaveSettings), on a GUI state change and on exit. A
    // scripted run (Scripted()) neither reads nor writes it.
    void LoadSettings();
    void SaveSettings();
    void AutosaveSettings();
    nlohmann::json SettingsJson();
    std::vector<settings::Row> SettingsTable();
    void SettingsGather();          // m_set <- the values that are not plain variables
    void SettingsScatter();         // and back
    struct SettingProxies { int quickQuality = 0, fullQuality = 1, previewQuality = 2; double lookSensitivity = 0.002; };
    SettingProxies     m_set;
    settings::Autosave m_autosave;
    double             m_autosaveNext = 0.0;
    // Esc opens the pause menu (session actions and their submenus) in the side bar;
    // Tab opens the adjustment pages there instead.
    using MenuKind = shell::MenuKind;
    MenuKind m_menuKind = MenuKind::Adjust;
    // Esc pauses: nothing is traced once the picture has settled, the ship and the timeline
    // stand still. Tab (adjustments) does not: the view stays live and the ship keeps flying.
    bool Paused() const { return shell::Paused(ShellState()); }
    shell::State ShellState() const { return {m_uiState, m_menuKind, m_pauseSub}; }
    void ApplyShell(const shell::State& next);   // a key's transition, with its side effects
    int      m_pauseSub = 0;        // 0 main list, 1 scenario files, 2 presets, 3 key bindings, 4 overlays
    void DrawPauseMenu();           // contents of the side bar while paused
    KeyBindings m_binds;

    // ---- Quick render: a full-quality trace of the current view, in place -----
    // Started with a key or, opt-in, after the view has rested for a while. Unlike
    // render mode nothing is locked: moving the camera or changing a setting drops
    // back to the realtime preview.
    void StartQuickRender();
    bool        m_quickFull        = false;
    bool        m_idleRefine       = false;   // opt-in: quick render after m_idleRefineDelay s at rest
    float       m_idleRefineDelay  = 2.0f;
    enum class FullQuality : int;                              // defined below
    FullQuality m_quickQuality     = static_cast<FullQuality>(0);   // Draft
    double      m_lastChangeTime   = 0.0;     // last camera / scene change
    bool        m_quickShotPending = false;
    std::string m_toast;                 // short message shown by the HUD
    void ShowToast(std::string text, double seconds = 3.0);
    double      m_toastUntil = 0.0;
    void DrawJobSizeControl();
    // Valid ranges of the job and pacing settings, shared by every slider that shows them
    // and by LoadSettings.
    struct Range { double lo, hi; };
    static constexpr Range kGpuShare     {0.3, 1.0};      // GUI floor; --duty / BHR_BG_DUTY may go to 0.05
    static constexpr Range kJobBudgetMs  {20.0, 1000.0};  // per submission; the Windows GPU watchdog is 2 s
    static constexpr Range kLiveBudgetMs {8.0, 250.0};
    static constexpr Range kPreviewSteps {64.0, 4096.0};
    // The controls several panels repeat (main menu options, render job page, render mode,
    // the Renderer group, the job overlay). True when the value changed.
    bool GpuShareSlider(const char* label);
    bool BudgetSlider(const char* label, double& ms, Range r);
    bool QualityCombo(const char* label, FullQuality& q, const char* draftName = "Draft (1 ray per pixel)",
                      const char* finalName = "Final (supersampled)");

    // Scenario = black-hole params + camera pose + render settings + sky source in
    // one JSON file. Presets are built-in scenarios; the last session is saved on exit.
    void InitScenarios();
    int  PresetCount() const;
    const char* PresetName(int i) const;
    const char* PresetNote(int i) const;
    void ApplyPreset(int i);
    bool SaveScenario(const std::string& path, std::string& err) const;
    bool LoadScenario(const std::string& path, std::string& err);
    void SaveSession();
    void AddRecent(const std::string& path);
    void ApplyDisplayChoice();
    // Applies the main-menu selection and leaves the menu. False (with
    // m_startup.status set) when the selected scenario could not be loaded.
    bool EnterRender();

    UiState    m_uiState     = UiState::Startup;
    StudioStep m_studioStep  = StudioStep::Setup;
    std::string m_studioStatus;
    GpuPostChain m_fullPost;                 // the same grade over the full render's HDR (TileRenderer)
    bool       m_fullPostValid = false;
    post::PostProcessSettings m_fullPostLast{};
    GpuPostChain* m_shownPost = nullptr;     // the chain whose image is on screen (null: none)
    GpuPostChain m_livePost;              // desktop preview post FX (shares m_postSettings / m_vrPostEnabled)
    bool       m_livePostReady = false;
    bool       m_livePostValid = false;  // the post image matches the current input and settings
    post::PostProcessSettings m_livePostLast{};
    bool       m_previewHold   = true;   // stop tracing the preview once it has settled
    bool       m_previewSettled = false;
    // The sky-only image is on the shared HDR target and nothing since has changed what it shows:
    // the full-screen sky pass (about 15 ms at 1080p) is skipped until the camera, the parameters,
    // the mode or the target size change.
    bool       m_skyOnlyDrawn = false;
    uint32_t   m_previewFullFrames = 0;  // full-density preview frames since the last change
    MenuPage   m_menuPage    = MenuPage::Home;
    bool       m_skipStartup = false;
    bool       m_relaunch    = false;
    VRRequest  m_relaunchVR  = VRRequest::Off;
    GuiTexture m_menuBg;                 // main-menu background still
    float      m_panelAnim   = 0.0f;     // 0 = hidden, 1 = fully open
    double     m_hintUntil   = 0.0;      // HUD key hint is bright until this time
    bool       m_showHud     = true;     // corner HUD while flying
    int        m_distUnit    = 0;        // units::Dist (0 = Auto)
    int        m_speedUnit   = 0;        // units::Speed (0 = Auto)
    bool       m_hudWasTracing = false;  // full-render progress bookkeeping for the HUD
    double     m_hudLastProgress = 0.0;
    double     m_hudTraceStart = 0.0;
    double     m_hudDoneAt   = -100.0;
    bool       m_showFlight  = false;    // cockpit overlay (H)
    float      m_panelWidthPx = 0.0f;    // visible width of the side panel this frame
    char       m_panelFilter[64] = "";   // inspector search text
    std::string m_panelPage = "Renderer";  // the settings page shown when nothing is searched
    bool       m_showStats   = false;    // frame counter and graphs (F3)
    int        m_inputFrame  = -1;       // GUI frame whose key events were last read
    ui::History m_histFrameMs{240};
    ui::History m_histTraceMs{240};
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
    StartupUI m_startup;

    // ---- Render lock ---------------------------------------------------------
    // Locked = nothing that would restart the full render is accepted: camera
    // input, render mode / quality, Black Hole and Sky tabs, mesh loading, window
    // resize. Exposure, bloom, debug view and post FX stay live.
    bool        RenderLocked() const;
    const char* LockReason() const;
    bool m_renderLock   = false;   // user toggle (L)
    bool m_lockApplied  = false;   // window-resizable state currently applied

    // ---- Full-render quality -------------------------------------------------
    // Draft = the same fp64 tracer with 1 ray per pixel (no supersampling).
    enum class FullQuality : int { Draft = 0, Final = 1 };
    FullQuality EffectiveQuality() const;
    FullQuality m_fullQuality    = FullQuality::Final;
    FullQuality m_lastQuality    = FullQuality::Final;

    // ---- Render jobs: background still / sequence ----------------------------
    struct RenderJob
    {
        enum class Kind { None, Still, Sequence } kind = Kind::None;
        bool        armed        = false;   // sequence: pose applied for 'frame'
        bool        exitWhenDone = false;
        bool        headless     = false;
        int         frame        = 0;
        int         frameCount   = 1;
        int         framesWritten = 0;
        int         framesSkipped = 0;
        std::string path;                   // still: .exr file; sequence: directory
        std::string name;                   // sequence file prefix
        bool        skipExisting = true;
        RenderMode  restoreMode  = RenderMode::Progressive;
        std::chrono::steady_clock::time_point start{};
        double      frameSecondsSum = 0.0;
        std::chrono::steady_clock::time_point rateClock{};
        uint64_t    ratePixels = 0;
        double      rateEma    = 0.0;       // traced pixels per wall-clock second
        double      gpuMsBase  = 0.0;       // TileRenderer::GetGpuMsTotal() at job start (duty bucket)
    };
    bool JobActive() const { return m_job.kind != RenderJob::Kind::None; }
    // A scripted run (a headless job or the BHR_SHOT auto-capture): it neither reads nor
    // writes the user's settings and session files.
    bool Scripted() const;
    void BeginJob(RenderJob::Kind kind, const std::string& path, bool exitWhenDone);   // shared by the two below
    void RequestExit(int exitCode);   // close the window; main() returns exitCode
    void StartStillJob(const std::string& path, bool exitWhenDone);
    void StartSequenceJob(const std::string& dir, const std::string& name, bool exitWhenDone);
    void FinishJob(bool ok, const std::string& message);
    void JobPreFrame();
    void JobPostFrame();
    void ThrottleGpu();
    void RenderJobFrameMinimized();
    bool PrepareTrace(RenderMode effective);    // shared by the presented and the minimised frame
    void DrawJobOverlay();
    std::string SequenceFramePath(int frame) const;
    std::string JobMetadata(double timelineTime) const;
    int  CurrentTraceSsaa() const;
    void SeedCalibration();
    void SaveCalibration();
    void StartHeadlessJob();
    // Offscreen render size for GUI-started jobs (0 = the window size).
    void BeginJobRenderSize();
    void EndJobRenderSize();
    int  m_jobRenderW = 0, m_jobRenderH = 0;
    bool m_jobSizeApplied = false;
    RenderJob       m_job;
    std::string     m_jobStatus;
    double          m_dutyCycle        = 0.8;    // GPU share during jobs
    double          m_liveBudgetMs     = 50.0;   // per-frame trace budget, live tile view
    double          m_jobBudgetMs      = 150.0;  // background job (desktop stays usable)
    double          m_headlessBudgetMs = 400.0;  // headless (nothing else to keep smooth)
    HeadlessRequest m_headless;
    int             m_exitCode = 0;

    // ---- Timeline ------------------------------------------------------------
    void        DrawTimelinePanel();
    void        UpdateTimelinePlayback();
    void        ApplyTimelineSample(double t);
    TimelineKey CaptureKey(double t) const;
    // Telemetry of the last applied timeline sample, while the camera is still at that
    // sample's position (nullptr otherwise: the user moved the camera, or there is none).
    const TimelineTelemetry* CurrentTelemetry() const;
    // Keeps params.cameraVel in step with CurrentTelemetry() (zero when it is gone).
    void        SyncCameraVelocity();
    Timeline    m_timeline;
    bool              m_sampleHasTelemetry = false;
    TimelineTelemetry m_sampleTelemetry;
    DVec3             m_samplePos{0.0};
    double            m_sampleTime = 0.0;
    double      m_playhead       = 0.0;
    double      m_keySpacing     = 2.0;
    bool        m_playing        = false;
    bool        m_loop           = false;
    bool        m_recording      = false;
    double      m_recordInterval = 0.25;
    double      m_recordStart    = 0.0;
    double      m_recordOffset   = 0.0;
    double      m_recordLastKey  = -1e9;
    char        m_timelinePath[512] = "timeline.json";
    char        m_seqDir[512]       = "frames";
    char        m_seqName[128]      = "shot";
    bool        m_seqSkipExisting   = true;
    std::string m_timelineStatus;

    // GLFW scroll callback (chains to ImGui's). Accumulates wheel ticks into
    // m_scrollDelta, consumed by ProcessInput.
    static void ScrollCallback(GLFWwindow* window, double xoffset, double yoffset);
    static Application* s_scrollApp;      // the callback's way to the application (not the GLFW user pointer)

    Window            m_window;
    SkyRenderer       m_sky;
    Renderer          m_renderer;
    BlackHoleRenderer m_blackHole;
    SparseRenderer    m_sparse;
    bool              m_previewSinglePrecision = true; // float32 preview tracer; the full render stays float64
    TileRenderer      m_tile;
    ImGuiBackend      m_imgui;
    Timer             m_timer;
    Camera            m_camera;

    // Mouse state
    double m_lastMouseX   = 0.0;
    double m_lastMouseY   = 0.0;
    bool   m_firstMouse   = true;
    int    m_cursorMode   = -1;     // current GLFW cursor input mode (-1 = unset)
    double m_scrollDelta  = 0.0;    // accumulated scroll-wheel ticks
    void (*m_prevScrollCb)(GLFWwindow*, double, double) = nullptr;

    // Render state
    // Progressive (the realtime preview) except while render mode traces a full render.
    RenderMode m_renderMode        = RenderMode::Progressive;
    RenderMode m_lastEffectiveMode = RenderMode::Progressive;

    // Previous camera data for motion detection
    Mat4       m_prevViewProj{1.0f};
    bool       m_havePrevCam = false;

    // Snapshot of the black-hole params (packed GPU layout) to detect edits and
    // restart the progressive tile sweep when any parameter changes.
    GpuBlackHole m_prevBhParams{};
    bool         m_haveBhSnapshot = false;


    // Sky panel UI state. Recent-file lists are in-memory only (not saved
    // across sessions).
    struct SkyUIState
    {
        SkyLayout layout = SkyLayout::Procedural;
        char      equirectPath[256] = "";
        char      facePaths[6][256] = {};
        char      mergedCubePath[256] = "";
        std::vector<std::string>                recentEquirect;
        std::vector<std::array<std::string, 6>> recentCubeFaces;
        std::vector<std::string>                recentMerged;
        std::string lastError;
    };
    SkyUIState m_skyUI;

    // CPU post-process (CPU path). Default OFF — when off the live
    // view uses the existing GPU bloom+tonemap composite untouched. When on, the
    // converged Normal-view frame is graded with the shared PostProcessCore
    // (readback hdrColor -> grade -> upload to the display image) and TileRenderer
    // yields the Normal composite. Re-grades only when m_postDirty (settings
    // change or a fresh convergence), not per frame.
    post::CpuPostProcessBackend m_post;
    // THE post settings: live preview, VR and the graded final frame all read this one struct.
    post::PostProcessSettings   m_postSettings;
    // Draws every post control on `m_postSettings`; returns true on a change.
    bool DrawPostSettingsControls();
    // Effect system: m_postSettings resolved against this frame's drivers. Every
    // grade (live preview, VR, full live view, CPU post) uses m_postResolved. Drivers: the
    // timeline telemetry under the camera (history replayed from the timeline's first frame,
    // the same track PostProcessor builds from the rendered EXRs), else the manual values.
    post::PostProcessSettings   m_postResolved;
    post::PostFrameInput        m_postFrameIn{};
    post::PostDriverSample      m_postManualDrivers{};
    bool                        m_postManualOverride = false;
    post::PostDriverTrack       m_postTrack;
    uint64_t                    m_postTrackKey = 0;
    void UpdatePostResolved(long frameNo);
    void EnsurePostTrack();
    char        m_meshPath[512] = {};
    std::string m_meshStatus;
    bool                        m_cpuPostEnabled = false;
    bool                        m_postDirty      = true;

    // ---- VR state ----------------------------------------------------------
    static constexpr float kVRMinFps = 24.0f;   // hard floor the governor defends

    VRRequest      m_vrRequest = VRRequest::Off;
    VRSystem       m_vr;
    SparseRenderer m_vrSparse[2];               // one preview tracer per eye
    Image          m_vrEyeHdr[2];               // RGBA16F, traced at the active (scaled) extent
    Image          m_vrEyeSubmit[2];            // RGBA8 sRGB, full eye size, what the compositor gets
    GpuPostChain        m_vrPost[2];            // per-frame GPU grade of each eye (m_postSettings)
    DisplayPass         m_vrDisplay[2];         // post off: exposure + Reinhard of each eye (as the desktop preview)
    bool                m_vrPostEnabled = false;
    uint32_t            m_vrFrameCounter = 0;
    VkExtent2D     m_vrEyeExtent{};             // full per-eye size (runtime recommendation)
    VkExtent2D     m_vrActiveExtent{};          // traced this frame (<= m_vrEyeExtent)

    Image          m_vrPanelImage;              // the GUI as shown in the headset (swapchain format)
    VkExtent2D     m_vrPanelExtent{};
    bool           m_vrPanelDrawn    = false;   // drawn this frame, hand it over after submit
    bool           m_vrPanelEnabled  = true;    // show the GUI inside the headset
    bool           m_vrHudInHeadset  = true;    // head-locked HUD while flying
    bool           m_vrPanelWasMenu  = false;
    DMat4          m_vrMenuPose{1.0};           // tracking-from-panel, set when the menu opens
    float          m_vrPanelWidthM   = 1.6f;    // menu panel width in metres
    float          m_vrPanelDistM    = 1.7f;
    float          m_vrHudFovDeg     = 90.0f;   // horizontal angle the head-locked HUD wraps around you
    float          m_vrTurnRate      = 70.0f;   // smooth turn, degrees per second at full stick
    bool           m_vrPrevMenuBtn   = false;
    bool           m_vrPrevRecenterBtn = false;
    bool           m_vrPrevTrigger   = false;
    bool           m_vrLaserOnPanel  = false;

    DMat4          m_vrRecenterInv{1.0};        // tracking space -> rig space (yaw + position)
    bool           m_vrRecentered   = false;
    float          m_vrWorldScale   = 1.0f;     // scene units (M) per real metre
    bool           m_vrMirrorBoth   = true;     // desktop mirror: both eyes or left only
    bool           m_vrSinglePrecision = true;  // float32 tracer (BHR_VR_FP64=1 selects the double one)
    float          m_vrWeakFieldM   = 12.0f;    // analytic far-field beyond this impact parameter (0 = off)
    int            m_vrMaxSteps     = 192;      // geodesic step cap in VR (latency of the slowest ray)

    float          m_vrTargetFps    = 45.0f;    // governor aim (>= kVRMinFps)
    float          m_vrMinScale     = 0.6f;     // governor floor: eye resolution scale
    float          m_vrMinDensity   = 0.4f;     // governor floor: near-hole ray density
    float          m_vrBudget       = 0.25f;    // fraction of the full eye's pixels traced per frame
    float          m_vrResScale     = 0.5f;     // per-axis render scale derived from the budget
    float          m_vrDensity      = 1.0f;     // sample density derived from the budget
    float          m_vrFrameMs      = 0.0f;     // smoothed frame cost the governor steers by (GPU + CPU, or wall time)
    float          m_vrWallMs       = 0.0f;     // smoothed wall time between frames (the frame rate shown)
    float          m_vrCpuMs        = 0.0f;     // last frame: CPU time from the queue-idle wait to the submit
    float          m_vrGpuMs        = 0.0f;     // last frame: GPU time of its command buffer (timestamps)
    bool           m_vrCostTimed    = false;    // the last governor step used GPU + CPU cost (not wall time)
    bool           m_vrLastSubmitted = false;   // the previous frame was recorded and submitted
    uint32_t       m_vrLastSlot     = 0;        // its frame slot (for its timestamps)
    float          m_vrWorstMs      = 0.0f;     // worst frame in the current stats window
    int            m_vrHitchFrames  = 0;
    float          m_vrCeiling      = 1.0f;     // budget at the last overrun (relaxes slowly)
    int            m_vrOverruns     = 0;        // consecutive frames slower than the target
    long           m_vrFramesBelowFloor = 0;    // frames slower than kVRMinFps (after warm-up)
    double         m_vrStatsClock   = 0.0;
};

} // namespace bhr
