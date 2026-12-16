// GUI shell of the renderer app: switching between the Startup / Fly / Menu / Render
// states, the key bindings editor and toasts. The GUI itself lives in Ui/ (main menu,
// side panel, pause menu, render mode, HUD, timeline, stats), the files it reads and
// writes in SettingsIO.cpp and ScenarioIO.cpp, and the per-tab panel contents next to
// their features in Application.cpp.

#include "Application.h"
#include "App/Ui/Panels.h"
#include "Physics/KerrSchild.h"
#include "VR/VRSystem.h"


#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace bhr {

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
        m_hud.hintUntil = glfwGetTime() + 5.0;
    if (s == UiState::Startup)
        m_shellUi.menuPage = MenuPage::Home;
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
        DrawJobOverlay(view, m_jobs, m_uiCmds);
    else
        DrawPanels(view);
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
    m_shellUi.studioStep = StudioStep::Setup;
    m_shellUi.studioStatus.clear();
    SetUiState(UiState::Render);
}

void Application::StartStudioRender()
{
    BeginJobRenderSize();               // offscreen at the chosen size (no-op for "window size")
    m_post.cpuEnabled = false;
    m_post.dirty = true;
    m_mode.renderMode = RenderMode::Full;
    m_tile.Restart();
    m_shellUi.studioStatus.clear();
    m_shellUi.studioStep = StudioStep::Rendering;
}

void Application::StopStudioRender()
{
    m_mode.renderMode = RenderMode::Progressive;
    m_post.cpuEnabled = false;
    EndJobRenderSize();
    m_live.sparse.Invalidate();
    m_shellUi.studioStep = StudioStep::Setup;
}

void Application::ExitRenderStudio()
{
    if (m_shell.ui != UiState::Render)
        return;
    StopStudioRender();
    SetUiState(UiState::Fly);
}

// The GUI's snapshot of the frame (App/Ui/UiView.h), gathered once before the panels draw.
UiView Application::MakeUiView() const
{
    UiView v;
    v.now     = glfwGetTime();
    v.dtMs    = m_timer.DeltaTime() * 1000.0f;
    v.elapsed = static_cast<double>(m_timer.ElapsedTime());

    v.effective       = EffectiveMode(m_mode, ModeIn());
    v.quality         = EffectiveQuality(m_mode, JobActive());
    v.traceComplete   = m_tile.IsComplete();
    v.traceProgress   = m_tile.GetProgress();
    v.traceSeconds    = m_tile.GetTraceSeconds();
    v.traceMsPerFrame = m_tile.GetTraceMsPerFrame();
    v.traceUnits      = m_tile.GetUnitsLastFrame();
    v.traceTotalPixels  = m_tile.GetTotalPixels();
    v.traceTracedPixels = m_tile.GetTracedPixels();
    v.previewSettled  = m_live.previewSettled;
    v.tileAnalytic    = m_tile.GetAnalyticMode();
    v.tileDebugView   = static_cast<int>(m_tile.GetDebugView());
    v.tileExposureEV  = m_tile.GetExposureEV();
    v.tileBloom       = m_tile.GetBloomIntensity();
    const VkExtent2D ext = m_renderer.GetRenderExtent();
    v.renderW = ext.width;
    v.renderH = ext.height;
    v.renderOffscreen = m_renderer.HasRenderExtentOverride();
    v.passMs = &m_renderer.GetTimestamps().GetAllTimesMs();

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
    v.flightSpeed = FlightSpeed();
    if (m_flight.on)
        v.flightSpeedDeficit = m_flight.SpeedDeficit(m_scene.camera, bp);
    v.moveSpeed = m_scene.camera.GetMoveSpeed();
    v.mass      = bp.mass;
    v.vrHud = m_vr->IsActive() && VrHeadBasis(v.viewF, v.viewR, v.viewU);
    if (!v.vrHud)
        m_scene.camera.GetBasis(v.viewF, v.viewR, v.viewU);
    v.vrHudFovDeg = m_vrs.hudFovDeg;
    v.telemetry   = CurrentTelemetry();
    v.binds       = &m_binds;
    return v;
}

// ============================================================================
// Key bindings
// ============================================================================
void Application::ShowToast(std::string text, double seconds)
{
    m_hud.toast = std::move(text);
    m_hud.toastUntil = glfwGetTime() + seconds;
}

} // namespace bhr
