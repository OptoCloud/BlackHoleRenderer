// The desktop frame loop: MainLoop runs Frame, which is a fixed sequence of steps (begin,
// capture, minimised, lock, begin GPU frame, playback and job, BuildView, nav, mode change,
// PrepareTrace, sky lens, RecordView, PresentView, GUI, end, after-submit work, throttle).
// The steps are free functions over narrow contexts (App/Frame/); Frame builds the contexts
// from the application's members. Also the frame of a job whose window is minimised or hidden.

#include "App/Application.h"
#include "App/AppParts.h"
#include "App/FrameView.h"
#include "App/Capture.h"
#include "App/Frame/DisplayOutput.h"
#include "App/Frame/FarProbe.h"
#include "App/Frame/FramePacing.h"
#include "App/Frame/FramePrepare.h"
#include "App/Frame/FramePresent.h"
#include "App/Frame/FrameRecord.h"
#include "App/Frame/TracerDeps.h"
#include "FlatSpace/SkyRenderer.h"
#include "Trace/TracedBodyGpu.h"
#include "UI/ImGuiBackend.h"
#include "VR/VRSystem.h"
#include "Utils/Env.h"
#include "Utils/Log.h"

#include <algorithm>

#include <GLFW/glfw3.h>

namespace bhr {

void Application::MainLoop()
{
    // Optional headless auto-capture: BHR_SHOT=<frame> captures an EXR at that
    // frame then exits. Used to verify the GPU render without interactive input.
    long shotFrame = -1;
    EnvNumber("BHR_SHOT", shotFrame, 0.0, 2e9);
    // BHR_SHOT_PREVIEW=1 captures the progressive preview instead (at the camera of
    // --timeline / --time when given), to check the preview path without a person.
    const bool shotPreview = shotFrame >= 0 && EnvFlag("BHR_SHOT_PREVIEW");
    if (shotFrame >= 0 && !shotPreview) m_mode.renderMode = RenderMode::Full; // capture the converged final path
    if (shotPreview && m_jobs.headless.kind == HeadlessRequest::Kind::None && !m_jobs.headless.timeline.empty())
    {
        std::string err;
        if (m_timeline.Load(m_jobs.headless.timeline, TracedBody(), err))
            ApplyTimelineSample(m_jobs.headless.time);
        else
            LOG_ERROR("BHR_SHOT_PREVIEW: could not load timeline {}: {}", m_jobs.headless.timeline, err);
    }
    const ShotRequest shot{shotFrame, shotPreview};
    FrameClock clock;

    // Windows runs its own modal loop while the window is dragged or resized; the
    // window calls back into one frame from there so the view keeps rendering.
    m_window.SetModalFrame([&] { (void)Frame(/*poll=*/false, shot, clock); });
    while (!m_window.ShouldClose())
        if (!Frame(/*poll=*/true, shot, clock))
            break;
    m_window.SetModalFrame(nullptr);
}

// One frame. poll = false when called from inside the OS's modal move/size loop, which is
// already dispatching the events. False ends the loop.
bool Application::Frame(bool poll, const ShotRequest& shot, FrameClock& clock)
{
    const bool headless = m_jobs.headless.kind != HeadlessRequest::Kind::None;
    BeginFrameStep(poll, shot, clock);
    // The window's output mode follows its monitor; scripted runs keep the 8-bit path and
    // never query the display.
    if (!Scripted())
    {
        UpdateDisplayOutput({*m_renderer, m_live->output, m_live->set.display, m_window, m_vr->IsActive(), glfwGetTime()});
        // Highlights above paper white on an HDR output: the full render's composite and the
        // post chains roll off to the display's headroom (the preview's display pass reads
        // the same value). Scripted runs keep 1, so files and captures never depend on it.
        m_tile->SetDisplayHeadroom(m_live->output.headroom);
        m_post.settings.displayHeadroom = m_live->output.headroom;
    }
    else if (m_jobs.headless.picture)
    {
        // A headless picture in an HDR colour space (--colorspace rec2020-pq ...): the
        // composite rolls off to its peak / paper white. The EXR is not affected.
        m_tile->SetDisplayHeadroom(PictureHeadroom(PictureOptionsFor(*m_jobs.headless.picture)));
    }

    // VR owns the whole frame (its own pacing, per-eye renderers, submission).
    if (m_vr->IsActive())
    {
        if (!RenderVRFrame(static_cast<long>(clock.frameNo)))
            return false;
        ++clock.frameNo;
        return true;
    }

    // The final trace takes many frames, so wait for it to finish rather than
    // capturing a half-drawn frame; give up after a long while.
    const long frameNo = static_cast<long>(clock.frameNo);
    if (shot.frame >= 0 && frameNo >= shot.frame && (shot.preview || m_tile->IsComplete() || frameNo > shot.frame + 20000))
    {
        (void)SaveShownView(*m_renderer, *m_tile, m_mode.lastEffectiveMode, "auto_shot.exr", BuildScreenshotMetadata());
        if (EnvFlag("BHR_SHOT_RAW"))
            WriteCaptureExr("auto_shot_raw.exr", BuildScreenshotMetadata());
        if (EnvFlag("BHR_SHOT_PICTURE"))   // the display picture F12 would write (default settings)
            (void)SaveShownPicture({*m_renderer, *m_tile, m_live->shownPost, m_mode.lastEffectiveMode, m_live->output.headroom},
                                   "auto_shot.png", PictureOptionsFor(PictureExportSettings{}));
        return false;
    }
    ++clock.frameNo;

    if (MinimizedFrame())
        return true;
    ApplyRenderLock(m_pacing, m_window, RenderLocked());

    if (!m_renderer->BeginFrame())
    {
        if (m_renderer->WasResized())
            HandleResize(/*sceneChanged=*/false);
        return true;
    }

    // Start-up screen: nothing is traced or composited. The swapchain image is
    // only made drawable and the GUI covers all of it.
    if (m_shell.ui == UiState::Startup)
    {
        m_renderer->BlitImagesToSwapchain({});
        DrawUiStep(/*jobOverlayOnly=*/false);
        m_renderer->EndFrame();
        return true;
    }

    // Timeline playback/recording and the render job pose the camera and the
    // params BEFORE the camera data is read, so this frame already uses them.
    if (shell::TimeAdvances(ShellState()))
        UpdateTimelinePlayback();
    JobPreFrame();

    const VkExtent2D extent = m_renderer->GetRenderExtent();
    FrameView view = BuildView({m_scene.camera, m_camMotion, m_mode, m_far}, TracedBody(),
                               {.width = extent.width, .height = extent.height, .clockNow = clock.now,
                                .wallNow = glfwGetTime(), .mode = ModeIn(), .headless = headless, .paused = Paused()});
    UpdateUniverseNav(m_scene, TracedBody(), *m_nearStars, m_nearStarsOn);
    if (TracedBody().starfieldNearAddress && m_nearStars->MapsChanged())
    {
        m_live->skyOnlyDrawn = false;
        m_live->sparse.Invalidate();
        if (view.effective == RenderMode::Full) m_tile->Restart();
    }
    const TracerDeps deps = Tracers();
    ApplyModeChange({m_mode, *m_live, *m_tile, *m_renderer}, view);
    SetTracerUnloaded(deps, *m_live, *m_farProbe, WantTracerUnloaded(view.effective, m_mode.renderMode, m_far.tier));

    // Detect black-hole parameter edits (from the UI last frame) and restart
    // the render so the change isn't half-applied across the swept frame.
    SyncCameraVelocity();   // drop the timeline 4-velocity once the camera leaves the sample pose
    view.paramsChanged = PrepareTrace({m_bhEdits, m_mode, m_live->sparse, *m_tile, m_jobs, *m_bodyGpu, *m_renderer},
                                      TracedBody(), view.effective);
    if (view.paramsChanged)
    {
        m_mode.quickFull = false;            // a parameter changed: back to the preview
        m_mode.lastChangeTime = glfwGetTime();
    }

    const bool cockpit = m_shell.ui == UiState::Fly && FlightActive() && m_gui->hud.showCockpit && m_gui->hud.showCabin
        && !Scripted() && !JobActive() && !m_vr->IsActive() && view.effective != RenderMode::Full;
    m_live->sparse.SetCockpit(cockpit);
    if (m_live->skyPass.SetCockpit(cockpit)) m_live->skyOnlyDrawn = false;
    if (view.effective == RenderMode::SkyOnly)
        UpdateSkyLens({deps, *m_farProbe, *m_live}, TracedBody(), m_scene.camera, m_mode.renderMode, view.height,
                      glfwGetTime());
    const bool pictureChanged = RecordView({*m_renderer, *m_live, *m_tile, m_post}, view, clock.frameNo);
    PresentView({*m_renderer, *m_live, *m_tile}, view.effective, pictureChanged);
    DrawUiStep(/*jobOverlayOnly=*/headless);

    m_renderer->EndFrame();
    const bool farSky = pictureChanged && view.effective == RenderMode::SkyOnly && view.farTier.tier > 0
                     && m_mode.renderMode == RenderMode::Progressive;
    const double skyMs = farSky ? m_renderer->GetTimestamps().GetTimeMs("SkyEnd") : 0.0;
    LimitFrameRate(m_pacing, JobActive() || m_vr->IsActive(), skyMs);
    EndFrameStep(view, clock);

    // GPU duty cycle: leave the GPU idle for part of every frame during a job.
    ThrottleGpu(m_jobs, *m_tile);
    return true;
}

// Events, the clock, input, settings autosave and this frame's grade.
void Application::BeginFrameStep(bool poll, const ShotRequest& shot, FrameClock& clock)
{
    if (poll)
        m_window.PollEvents();
    m_timer.Tick();
    clock.now = m_timer.ElapsedTime();
    clock.dt  = m_timer.DeltaTime();

    // Headless captures must be reproducible: with input live, the mouse merely passing
    // over the capture window orbits the camera and every run frames something else.
    if (shot.frame < 0 && m_jobs.headless.kind == HeadlessRequest::Kind::None)
        ProcessInput();
    if (!Scripted())
        AutosaveSettings(m_settings, SettingsView(), glfwGetTime());

    // This frame's drivers -> the grade every chain uses (App/State/PostState.h).
    const bool fromTimeline = CurrentTelemetry() && !m_post.manualOverride;
    if (fromTimeline)
        EnsurePostTrack(m_post, m_timeline, TracedBody());
    ResolvePost(m_post, fromTimeline, m_player.sampleTime, static_cast<uint32_t>(clock.frameNo));
}

// Minimize: a minimized window has a 0x0 framebuffer. Do not build a swapchain for it;
// pause (the trace resumes where it was on restore). True when the frame is spent.
bool Application::MinimizedFrame()
{
    int fbw = 0, fbh = 0;
    glfwGetFramebufferSize(m_window.GetHandle(), &fbw, &fbh);
    // A hidden window (headless job without --show-window) is treated like a minimised
    // one while a job runs: trace and write without presenting anything.
    if (fbw != 0 && fbh != 0 && !(m_window.IsHidden() && JobActive()))
        return false;
    // A background job keeps tracing without presenting.
    if (JobActive())
        RenderJobFrameMinimized();
    else
        glfwWaitEventsTimeout(0.05);
    return true;
}

// The GUI over the swapchain image (window sized; the render extent may differ).
void Application::DrawUiStep(bool jobOverlayOnly)
{
    m_imgui->NewFrame();
    m_gui->hud.cabin.visible = false;
    DrawUI(jobOverlayOnly);
    m_imgui->DrawCabin(m_gui->hud.cabin);
    m_imgui->Render(m_renderer->GetCurrentCmd(), m_renderer->GetCurrentImageView(), m_renderer->GetSwapchainExtent());
}

// After submit: the queued screenshot, the render job's write and advance, the CPU grade.
void Application::EndFrameStep(const FrameView& view, const FrameClock& clock)
{
    if (m_quickShotPending)             // after submit, like every readback
    {
        m_quickShotPending = false;
        // The display picture (the export settings; Rec.2020 PQ on an HDR output) and the linear EXR.
        const image::PictureOptions picture =
            PictureOptionsFor(m_live->set.picture, HdrOutputLevels(*m_renderer, *m_live, m_vr->IsActive()));
        ShowToast(QuickScreenshot({*m_renderer, *m_tile, m_live->shownPost, view.effective, m_live->output.headroom},
                                  picture, BuildScreenshotMetadata()), 5.0);
    }
    // Render job: frame finished -> write it, advance / finish (reads back
    // with the device idle, like the capture).
    JobPostFrame();

    CpuGradeStep({m_post, *m_tile, *m_renderer}, view, clock.frameNo);
}

void Application::RenderJobFrameMinimized()
{
    // Same per-frame state handling as MainLoop, but nothing is presented.
    if (!m_renderer->BeginComputeFrame())
    {
        glfwWaitEventsTimeout(0.05);
        return;
    }
    JobPreFrame();
    if (!JobActive())
    {
        // The job finished in JobPreFrame (sequence end): submit the empty frame.
        m_renderer->EndComputeFrame();
        return;
    }

    const VkExtent2D ext = m_tile->GetExtent();
    m_scene.camera.SetTime(m_timer.ElapsedTime());
    m_scene.camera.SetResolution(Vec2(static_cast<float>(ext.width), static_cast<float>(ext.height)));
    const CameraData camData = m_scene.camera.GetCameraData(static_cast<double>(ext.width) / static_cast<double>(ext.height));

    if (CameraMoved(m_camMotion, camData.viewProj))
        m_tile->Restart();
    if (m_mode.lastEffectiveMode != RenderMode::Full)
    {
        m_live->sparse.Invalidate();
        m_tile->Restart();
        m_mode.lastEffectiveMode = RenderMode::Full;
    }
    UpdateUniverseNav(m_scene, TracedBody(), *m_nearStars, m_nearStarsOn);   // the starfield inputs, as in Frame
    if (TracedBody().starfieldNearAddress && m_nearStars->MapsChanged()) m_tile->Restart();
    SyncCameraVelocity();
    (void)PrepareTrace({m_bhEdits, m_mode, m_live->sparse, *m_tile, m_jobs, *m_bodyGpu, *m_renderer}, TracedBody(),
                       RenderMode::Full);   // a minimised frame only exists while a job runs
    m_post.dirty = true;

    m_tile->Render(m_renderer->GetCurrentCmd(), camData);
    m_renderer->EndComputeFrame();
    JobPostFrame();
    ThrottleGpu(m_jobs, *m_tile);
}

} // namespace bhr
