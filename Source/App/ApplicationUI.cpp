// GUI shell of the renderer app: switching between the Startup / Fly / Menu / Render
// states, the key bindings editor and toasts. The GUI itself lives in Ui/ (main menu,
// side panel, pause menu, render mode, HUD, timeline, stats), the files it reads and
// writes in SettingsIO.cpp and ScenarioIO.cpp, and the per-tab panel contents next to
// their features in Application.cpp.

#include "App/Application.h"
#include "App/AppParts.h"
#include "App/Ui/Panels.h"
#include "App/Capture.h"
#include "App/Frame/DisplayOutput.h"
#include "App/State/Ship.h"
#include "App/Ui/UiHelpers.h"
#include "Physics/KerrSchild.h"
#include "Renderer/BootProgress.h"
#include "Renderer/BootScreen.h"
#include "Utils/Log.h"
#include "VR/VRSystem.h"


#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace bhr {

// One frame of the start-up progress screen, drawn between pipeline builds on a cold start.
// It is a console-style panel drawn on the CPU (BootScreen), not ImGui: nothing here needs a
// pipeline, so it works while the driver is still compiling them.
void Application::DrawBootFrame(const boot::Step& step)
{
    static boot::ScreenState state;
    glfwPollEvents();                          // keep the window answering while the driver compiles
    state.lines.push_back(std::filesystem::path(step.what).stem().string());
    state.done     = step.done;
    state.expected = std::max(step.expected, 1);
    state.before   = step.before;
    state.share    = step.share;
    const bool shown = m_renderer->PresentCpuFrame([](std::vector<uint32_t>& px, uint32_t w, uint32_t h) {
        boot::DrawScreen(px, w, h, state);
    });
    static int calls = 0;
    if (calls++ < 2)
        LOG_INFO("Boot frame {}: {} ({} / {}, {})", calls, shown ? "presented" : "no frame", step.done, step.expected, step.what);
}

// ============================================================================
// State
// ============================================================================
void Application::SetUiState(UiState s)
{
    if (s == m_shell.ui)
        return;
    m_shell.ui = s;
    SaveSettings();
    m_input.firstMouse = true;     // no camera jump from the cursor mode change
    if (s == UiState::Fly)
        m_gui->hud.hintUntil = glfwGetTime() + 5.0;
    if (s == UiState::Startup)
        m_gui->shellUi.menuPage = MenuPage::Home;
}

void Application::ApplyShell(const shell::State& next)
{
    const shell::State cur = ShellState();
    if (next == cur)
        return;
    if (cur.ui == UiState::Render && next.ui != UiState::Render)
        ExitRenderStudio();                 // restores the preview, then leaves to Fly
    m_shell.kind = next.kind;
    m_shell.pauseSub = next.pauseSub;
    SetUiState(next.ui);
}

void Application::DrawUI(bool jobOverlayOnly)
{
    const UiView view = MakeUiView();
    if (jobOverlayOnly)
        DrawJobOverlay(view, m_jobs, m_gui->cmds);
    else
    {
        const GuiRefs refs{*m_gui, m_shell, m_input, m_pacing, m_jobs, m_mode, m_post, m_live->set, m_far, m_timeline, m_player, m_flight,
                           m_scene, TracedBody(), m_nearStars->Field(), m_vrs->set, m_vrGov};
        DrawGui(view, refs, m_gui->cmds);
    }
    ExecUiCommands();
}

// ============================================================================
// Render mode (R): set up, trace and grade a full-quality render.
// While it is open the camera and every scene control are locked (RenderLocked),
// so nothing can change the picture between the render and its grade.
// ============================================================================
void Application::EnterRenderStudio()
{
    if (m_shell.ui == UiState::Render || JobActive() || m_vr->IsActive())
        return;
    m_player.playing = false;
    m_player.recording = false;
    m_gui->shellUi.studioStep = StudioStep::Setup;
    m_gui->shellUi.studioStatus.clear();
    SetUiState(UiState::Render);
}

void Application::StartStudioRender()
{
    BeginJobRenderSize();               // offscreen at the chosen size (no-op for "window size")
    m_post.cpuEnabled = false;
    m_post.dirty = true;
    m_mode.renderMode = RenderMode::Full;
    m_tile->Restart();
    m_gui->shellUi.studioStatus.clear();
    m_gui->shellUi.studioStep = StudioStep::Rendering;
}

void Application::StopStudioRender()
{
    m_mode.renderMode = RenderMode::Progressive;
    m_post.cpuEnabled = false;
    EndJobRenderSize();
    m_live->sparse.Invalidate();
    m_gui->shellUi.studioStep = StudioStep::Setup;
}

void Application::ExitRenderStudio()
{
    if (m_shell.ui != UiState::Render)
        return;
    StopStudioRender();
    SetUiState(UiState::Fly);
}

// The main menu's selection (App/Ui/MainMenu.cpp): load it and leave the menu. False (with
// m_gui->startup.status set) when the selected scenario could not be loaded.
bool Application::EnterRender()
{
    m_gui->startup.status.clear();
    std::string err;
    switch (m_gui->startup.kind)
    {
        case 1:
            if (!LoadScenario(kLastSession, err))
            {
                m_gui->startup.status = "Could not resume the last session: " + err;
                return false;
            }
            break;
        case 2:
            if (!LoadScenario(m_gui->startup.file, err))
            {
                m_gui->startup.status = "Could not load " + m_gui->startup.file + ": " + err;
                return false;
            }
            AddRecent(m_gui->startup.file);
            break;
        default:
            ApplyPreset(m_gui->startup.preset);
            break;
    }
    ApplyDisplayChoice(m_pacing, m_window, m_gui->startup);
    if (m_flight.on)                       // restored from settings: flight is flown in free-fly
        m_scene.camera.SwitchToFreeFly();
    m_live->sparse.Invalidate();
    m_tile->Restart();
    m_camMotion.havePrev = false;
    SetUiState(UiState::Fly);
    return true;
}

// The GUI's snapshot of the frame (App/Ui/UiView.h), gathered once before the panels draw.
UiView Application::MakeUiView() const
{
    UiView v;
    v.now     = glfwGetTime();
    v.dt      = m_timer.DeltaTime();
    v.dtMs    = m_timer.DeltaTime() * 1000.0f;
    v.elapsed = static_cast<double>(m_timer.ElapsedTime());

    v.effective       = EffectiveMode(m_mode, ModeIn());
    v.quality         = EffectiveQuality(m_mode, JobActive());
    v.traceComplete   = m_tile->IsComplete();
    v.traceProgress   = m_tile->GetProgress();
    v.traceSeconds    = m_tile->GetTraceSeconds();
    v.traceMsPerFrame = m_tile->GetTraceMsPerFrame();
    v.traceUnits      = m_tile->GetUnitsLastFrame();
    v.traceTotalPixels  = m_tile->GetTotalPixels();
    v.traceTracedPixels = m_tile->GetTracedPixels();
    v.previewSettled  = m_live->previewSettled;
    v.tileAnalytic    = m_tile->GetAnalyticMode();
    v.tileDebugView   = static_cast<int>(m_tile->GetDebugView());
    v.tileExposureEV  = m_tile->GetExposureEV();
    v.tileBloom       = m_tile->GetBloomIntensity();
    const VkExtent2D ext = m_renderer->GetRenderExtent();
    v.renderW = ext.width;
    v.renderH = ext.height;
    v.renderOffscreen = m_renderer->HasRenderExtentOverride();
    v.passMs = &m_renderer->GetTimestamps().GetAllTimesMs();
    v.previewQuality = static_cast<int>(m_live->sparse.GetQuality());
    v.previewFp32    = m_live->previewSinglePrecision;
    v.previewDensity = m_live->sparse.GetDensity();
    v.previewFramesSinceMove = m_live->sparse.GetFramesSinceInvalidation();
    glfwGetFramebufferSize(m_window.GetHandle(), &v.windowW, &v.windowH);
    {
        const DisplaySettings ds = EffectiveDisplaySettings(m_live->set.display);
        const DisplayInfo* monitor = m_live->output.display ? &*m_live->output.display : nullptr;
        v.outputMode     = m_renderer->GetOutputMode();
        v.paperWhiteNits = PaperWhiteNits(ds, monitor);
        v.peakNits       = PeakNits(ds, monitor);
        v.outputModeEnv  = DisplayModeFromEnv();
        v.output         = &m_live->output;
    }

    v.jobActive    = JobActive();
    v.vrActive     = m_vr->IsActive();
    v.renderLocked = RenderLocked();
    v.lockReason   = LockReason();
    v.flightActive = FlightActive();
    v.freeFly      = m_scene.camera.GetMode() == CameraMode::FreeFly;

    const BlackHoleParams& bp = TracedBody();
    {
        const DVec3  rel = m_scene.camera.GetWorldPosition() - bp.center;
        const double r   = physics::KerrRadius<double>(rel, bp.spin);
        v.rOverM   = r / bp.mass;
        v.altOverM = (r - bp.OuterHorizon()) / bp.mass;
        v.latDeg   = r > 0.0 ? 90.0 - std::acos(std::clamp(rel.z / r, -1.0, 1.0)) * 180.0 / PI : 0.0;
    }
    v.spinOverM  = bp.spin / bp.mass;
    v.metresPerM = units::MetresPerM(bp.bhLog10SolarMass);
    v.yawRad   = m_scene.camera.GetYaw();
    v.pitchRad = m_scene.camera.GetPitch();
    v.rollRad  = m_scene.camera.GetRoll();
    v.fovYRad  = m_scene.camera.GetFovY();
    // Attitude in the chosen reference; in the headset the horizon and heading are where the head looks.
    if (DVec3 hf, hr, hu; VrHeadBasis(hf, hr, hu))
        m_flight.Attitude(hf, hu, m_scene.camera.GetWorldPosition() - bp.center, v.attPitchDeg, v.attRollRad, v.attHeadingDeg);
    else
        m_flight.Attitude(m_scene.camera, bp, v.attPitchDeg, v.attRollRad, v.attHeadingDeg);
    v.flightSpeed = m_flight.Speed(m_scene.camera, bp);
    if (m_flight.on)
    {
        v.flightSpeedDeficit = m_flight.SpeedDeficit(m_scene.camera, bp);
        if (m_nearStarsOn && bp.skyProcedural && (m_flight.course.Active() || v.flightSpeedDeficit <= 0.01))
            v.contactCount = m_nearStars->Field().NearestInto(m_scene.nav.GalaxyModelPositionPc(),
                                                              m_scene.nav.GalaxyToTierMatrix(), v.contacts);
    }
    v.moveSpeed = m_scene.camera.GetMoveSpeed();
    v.mass      = bp.mass;
    v.vrHud = m_vr->IsActive() && VrHeadBasis(v.viewF, v.viewR, v.viewU);
    if (!v.vrHud)
        m_scene.camera.GetBasis(v.viewF, v.viewR, v.viewU);
    v.vrHudFovDeg = m_vrs->set.hudFovDeg;
    if (v.vrActive)
    {
        v.vrHmdName   = m_vr->GetHmdName().c_str();
        v.vrDisplayHz = m_vr->GetDisplayHz();
        v.vrSimulated = m_vr->GetBackend() == VRSystem::Backend::Simulated;
        v.vrEyeW    = m_vrs->eyeExtent.width;
        v.vrEyeH    = m_vrs->eyeExtent.height;
        v.vrActiveW = m_vrs->activeExtent.width;
        v.vrActiveH = m_vrs->activeExtent.height;
        for (int hand = 0; hand < 2; ++hand)
        {
            const VRSystem::Controller& c = m_vr->GetController(hand);
            v.vrPads[hand] = {c.connected, c.stick.x, c.stick.y, c.trigger};
        }
    }
    v.telemetry   = CurrentTelemetry();
    v.binds       = &m_gui->binds;
    return v;
}

// Flight mode with its instruments (corner HUD, cockpit) and a toast (App/State/Ship.h).
void Application::SetFlightMode(bool on)
{
    if (!bhr::SetFlightMode(m_flight, m_scene.camera, on))
        return;
    if (on)
        m_gui->hud.showCorner = m_gui->hud.showCockpit = true;   // the flight instruments come with flight mode
    ShowToast(on ? "Flight mode on: keys and mouse are thrusters" : "Flight mode off", 3.0);
}

// ============================================================================
// Key bindings
// ============================================================================
void Application::ShowToast(std::string text, double seconds)
{
    m_gui->hud.toast = std::move(text);
    m_gui->hud.toastUntil = glfwGetTime() + seconds;
}

} // namespace bhr
