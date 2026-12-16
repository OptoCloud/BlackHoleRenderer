// The desktop frame loop: MainLoop runs Frame, which is a fixed sequence of steps (begin,
// capture, minimised, lock, begin GPU frame, playback and job, BuildView, mode change,
// PrepareTrace, RecordView, PresentView, GUI, end, after-submit work, throttle). Also the
// trace preparation shared by every traced frame and the frame of a job whose window is
// minimised or hidden.

#include "Application.h"
#include "FrameView.h"
#include "BlackHole/BlackHoleRenderer.h"
#include "UI/ImGuiBackend.h"
#include "VR/VRSystem.h"
#include "Utils/Env.h"
#include "Utils/Log.h"

#include <algorithm>
#include <cstring>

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
    if (shot.frame >= 0 && frameNo >= shot.frame && (shot.preview || m_tile.IsComplete() || frameNo > shot.frame + 20000))
    {
        SaveShownView("auto_shot.exr", "");
        if (EnvFlag("BHR_SHOT_RAW"))
            WriteCaptureExr("auto_shot_raw.exr", BuildScreenshotMetadata());
        return false;
    }
    ++clock.frameNo;

    if (MinimizedFrame())
        return true;
    ApplyRenderLock();

    if (!m_renderer.BeginFrame())
    {
        if (m_renderer.WasResized())
            HandleResize(/*sceneChanged=*/false);
        return true;
    }

    // Start-up screen: nothing is traced or composited. The swapchain image is
    // only made drawable and the GUI covers all of it.
    if (m_shell.ui == UiState::Startup)
    {
        m_renderer.BlitImagesToSwapchain({});
        DrawUiStep(/*jobOverlayOnly=*/false);
        m_renderer.EndFrame();
        return true;
    }

    // Timeline playback/recording and the render job pose the camera and the
    // params BEFORE the camera data is read, so this frame already uses them.
    if (shell::TimeAdvances(ShellState()))
        UpdateTimelinePlayback();
    JobPreFrame();

    FrameView view = BuildView(clock, headless);
    ApplyModeChange(view);

    // Detect black-hole parameter edits (from the UI last frame) and restart
    // the render so the change isn't half-applied across the swept frame.
    view.paramsChanged = PrepareTrace(view.effective);
    if (view.paramsChanged)
    {
        m_mode.quickFull = false;            // a parameter changed: back to the preview
        m_mode.lastChangeTime = glfwGetTime();
    }

    const bool pictureChanged = RecordView(view, clock);
    PresentView(view.effective, pictureChanged);   // App/Present.cpp
    DrawUiStep(/*jobOverlayOnly=*/headless);

    m_renderer.EndFrame();
    LimitFrameRate();
    EndFrameStep(view, clock);

    // GPU duty cycle: leave the GPU idle for part of every frame during a job.
    ThrottleGpu();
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
    AutosaveSettings();                 // no-op for scripted runs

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

// Render lock: the window cannot be resized while the render is locked.
void Application::ApplyRenderLock()
{
    const bool locked = RenderLocked();
    if (locked != m_pacing.lockApplied)
    {
        glfwSetWindowAttrib(m_window.GetHandle(), GLFW_RESIZABLE, locked ? GLFW_FALSE : GLFW_TRUE);
        m_pacing.lockApplied = locked;
    }
}

// The camera of this frame, whether it moved, the far tier and the mode it renders in.
FrameView Application::BuildView(const FrameClock& clock, bool headless)
{
    FrameView v;
    const auto extent = m_renderer.GetRenderExtent();
    v.width    = extent.width;
    v.height   = extent.height;
    v.aspect   = static_cast<double>(extent.width) / static_cast<double>(extent.height);
    v.headless = headless;

    m_scene.camera.SetTime(static_cast<float>(clock.now));
    m_scene.camera.SetResolution(Vec2(static_cast<float>(extent.width), static_cast<float>(extent.height)));
    v.cam = m_scene.camera.GetCameraData(v.aspect);

    v.cameraMoved = CameraMoved(m_camMotion, v.cam.viewProj);
    if (v.cameraMoved)
    {
        m_mode.quickFull = false;            // the view changed: back to the preview
        m_mode.lastChangeTime = glfwGetTime();
    }

    UpdateUniverseNav();
    v.fovY = m_scene.camera.GetFovY();
    m_far = UpdateFarTier(m_far, TracedBody(),
                          {.camPos = m_scene.camera.GetWorldPosition(), .forward = m_scene.camera.GetForward(),
                           .fovY = v.fovY, .heightPx = extent.height, .aspect = v.aspect,
                           .tolerancePx = m_mode.farPixels});
    v.farTier   = m_far;
    v.effective = EffectiveMode(m_mode, ModeIn());
    v.relPos    = TracedBody().center - m_scene.camera.GetWorldPosition();
    v.jobActive = JobActive();
    v.paused    = Paused();
    v.vrActive  = false;                     // VR frames go through RenderVRFrame
    return v;
}

// When auto-mode flips from Progressive -> Full (or vice versa), invalidate the sparse
// accumulator so the next progressive pass doesn't show stale temporal history from a
// different path.
void Application::ApplyModeChange(const FrameView& view)
{
    const RenderMode effective = view.effective;
    if (effective != m_mode.lastEffectiveMode)
    {
        m_live.previewFullFrames = 0;
        m_live.skyOnlyDrawn = false;
        m_live.sparse.Invalidate();
        if (effective == RenderMode::Full)
        {
            m_tile.Restart();   // begin the trace under the picture that was on screen
            const VkExtent2D pe = m_live.sparse.GetActiveExtent();
            const VkExtent2D se = m_renderer.GetRenderExtent();
            if (m_mode.lastEffectiveMode == RenderMode::Progressive && !view.cameraMoved)
                m_tile.SeedFromImage(m_renderer.GetStorageImage(), pe.width == se.width ? se.width : 0u,
                                     pe.height == se.height ? se.height : 0u);
        }
        m_mode.lastEffectiveMode = effective;
    }
    // Any camera movement restarts the full render.
    if (effective == RenderMode::Full && view.cameraMoved)
        m_tile.Restart();

    // Unloaded tier: the hole cannot change a pixel, so the preview tracer's
    // per-pixel targets are freed until the camera comes back.
    SetTracerUnloaded(effective == RenderMode::SkyOnly && m_mode.renderMode == RenderMode::Progressive &&
                      m_far.tier >= 2);
}

// Records the frame's trace and its GPU grade. True when the picture changed (advances the
// output dither's seed).
bool Application::RecordView(const FrameView& view, const FrameClock& clock)
{
    // CPU post-process: mark the grade stale on any change.
    // TileRenderer keeps its Normal composite (live preview) until a fresh
    // grade has actually been uploaded; only then does it yield the view.
    if (view.cameraMoved || view.paramsChanged)
        m_post.dirty = true;
    const bool postOwnsNormal =
        m_post.cpuEnabled && !m_post.dirty &&
        view.effective == RenderMode::Full &&
        m_tile.GetDebugView() == TileRenderer::DebugView::Normal &&
        m_tile.IsComplete();
    // The GPU grade of the full render while it traces (and after, until a CPU grade
    // owns the view): the same chain as the preview, reading the tile HDR.
    const bool fullLive =
        m_post.livePostEnabled && m_live.livePostReady && !view.headless && !postOwnsNormal &&
        view.effective == RenderMode::Full &&
        m_tile.GetDebugView() == TileRenderer::DebugView::Normal;
    m_tile.SetSkipNormalComposite(postOwnsNormal || fullLive);
    m_live.shownPost = nullptr;
    bool pictureChanged = view.cameraMoved || view.paramsChanged;

    switch (view.effective)
    {
        case RenderMode::SkyOnly:     pictureChanged |= RecordSkyOnly(view); break;
        case RenderMode::Progressive: pictureChanged |= RecordPreview(view, clock); break;
        case RenderMode::Full:        pictureChanged |= RecordFull(view, clock, fullLive); break;
    }
    return pictureChanged;
}

// Far tier: the hole is unresolved but still lenses the stars beside it. The explicit "sky
// only" render mode stays a plain flat-space sky.
bool Application::RecordSkyOnly(const FrameView& view)
{
    const BlackHoleParams& bp = TracedBody();
    const DVec3 rel = bp.center - m_scene.camera.GetWorldPosition();
    const bool  lens = m_mode.renderMode == RenderMode::Progressive;
    m_renderer.SetSkyLens(static_cast<float>(rel.x), static_cast<float>(rel.y), static_cast<float>(rel.z),
                          lens ? static_cast<float>(bp.mass) : 0.0f);
    if (lens)
        UpdateFarPoint(m_scene.camera.GetFovY(), m_renderer.GetRenderExtent().height);
    else
        m_renderer.SetSkyPoint(0.0f, 0.0f, 0.0f, 0.0f);
    // UpdateFarPoint (above) re-measures the lensed point only when its inputs moved,
    // so it is the one thing that can change the picture with the camera still.
    if (view.cameraMoved || view.paramsChanged || !m_live.skyOnlyDrawn)
    {
        m_renderer.DispatchSky(view.cam);
        m_live.skyOnlyDrawn = true;
        return true;
    }
    return false;
}

bool Application::RecordPreview(const FrameView& view, const FrameClock& clock)
{
    const VkCommandBuffer cmd = m_renderer.GetCurrentCmd();
    m_live.sparse.SetPreviewSteps(static_cast<uint32_t>(std::clamp(m_live.set.previewSteps, 16, 4096)));
    m_live.sparse.SetWeakFieldImpact(-1.0f);   // closed-form far field, quarter-pixel accurate
    m_live.sparse.SetFarCamera(glm::length(m_scene.camera.GetWorldPosition() - TracedBody().center)
                               > static_cast<double>(SparseRenderer::kFloat32MaxRadius));
    // The preview refines to one ray per pixel and then repeats itself: nothing
    // accumulates over time. Once two full-density frames are on screen and
    // nothing has changed, stop tracing and keep showing the picture.
    const bool changed = view.cameraMoved || view.paramsChanged || m_live.sparse.NeedsReset() || !(m_live.set.previewHold || view.paused);
    const bool settled = !changed && m_live.previewFullFrames >= 2;
    if (!settled)
    {
        m_live.sparse.Render(cmd, view.cam, view.cameraMoved);
        m_live.previewFullFrames = (!view.cameraMoved && m_live.sparse.GetDensity() >= 1.0f) ? m_live.previewFullFrames + 1 : 0;
    }
    m_live.previewSettled = settled;
    bool pictureChanged = !settled;
    if (m_post.livePostEnabled && m_live.livePostReady)
    {
        m_live.shownPost = &m_live.livePost;
        // The post chain only has to run again when its input or its settings
        // changed (film grain changes every frame by design, except while paused:
        // Esc leaves the GPU idle).
        const bool postChanged = !settled || (post::PostIsTemporal(m_post.resolved) && !view.paused) || !m_live.livePostValid
                              || !(m_post.resolved == m_live.livePostLast);
        if (postChanged)
        {
            m_live.livePost.Record(cmd, {view.width, view.height}, m_post.resolved, static_cast<uint32_t>(clock.frameNo));
            m_live.livePostLast = m_post.resolved;
            m_live.livePostValid = pictureChanged = true;
        }
    }
    else
        m_live.livePostValid = false;
    return pictureChanged;
}

bool Application::RecordFull(const FrameView& view, const FrameClock& clock, bool fullLive)
{
    const VkCommandBuffer cmd = m_renderer.GetCurrentCmd();
    // Esc pauses a quick render too (it carries on when the menu closes); a job
    // runs on regardless.
    const bool traceNow = !view.paused || view.jobActive;
    bool pictureChanged = traceNow && !m_tile.IsComplete();
    if (traceNow)
        m_tile.Render(cmd, view.cam);
    if (fullLive)
    {
        m_live.shownPost = &m_live.fullPost;
        // Re-grade while the trace still adds to the image, or when the grade changed.
        const bool postChanged = (!m_tile.IsComplete() && traceNow) || (post::PostIsTemporal(m_post.resolved) && traceNow)
                              || !m_live.fullPostValid
                              || !(m_post.resolved == m_live.fullPostLast);
        if (postChanged)
        {
            m_live.fullPost.Record(cmd, {view.width, view.height}, m_post.resolved, static_cast<uint32_t>(clock.frameNo));
            m_live.fullPostLast  = m_post.resolved;
            m_live.fullPostValid = pictureChanged = true;
        }
    }
    else
        m_live.fullPostValid = false;
    return pictureChanged;
}

// The GUI over the swapchain image (window sized; the render extent may differ).
void Application::DrawUiStep(bool jobOverlayOnly)
{
    m_imgui->NewFrame();
    DrawUI(jobOverlayOnly);
    m_imgui->Render(m_renderer.GetCurrentCmd(), m_renderer.GetCurrentImageView(), m_renderer.GetSwapchainExtent());
}

// After submit: the queued screenshot, the render job's write and advance, the CPU grade.
void Application::EndFrameStep(const FrameView& view, const FrameClock& clock)
{
    if (m_quickShotPending)             // after submit, like every readback
    {
        m_quickShotPending = false;
        QuickScreenshot();
    }
    // Render job: frame finished -> write it, advance / finish (reads back
    // with the device idle, like the capture).
    JobPostFrame();

    // CPU post-process refresh. Once the full render has
    // converged in the Normal view, grade the linear hdrColor with the shared
    // PostProcessCore and upload it to the display image. Done after submit
    // (device idle) so hdrColor holds the converged result; presented next
    // frame and kept because TileRenderer then skips its Normal composite.
    // Runs once per convergence (m_post.dirty), not per frame.
    if (m_post.cpuEnabled && m_post.dirty
        && view.effective == RenderMode::Full
        && m_tile.GetDebugView() == TileRenderer::DebugView::Normal
        && m_tile.IsComplete()
        && m_post.cpu.Width() == view.width && m_post.cpu.Height() == view.height)
    {
        const uint32_t w = view.width, h = view.height;
        auto linear = m_renderer.ReadbackImageRGBA16F(m_tile.GetHdrColorImage(), w, h);
        if (linear.empty())     // readback failed: keep the buffer's previous content
            linear.assign(static_cast<size_t>(w) * h * 4, 0);
        std::memcpy(m_post.cpu.InputBuffer(), linear.data(),
                    static_cast<size_t>(w) * h * 4 * sizeof(uint16_t));
        m_post.resolved.frameIndex = static_cast<uint32_t>(clock.frameNo);
        m_post.cpu.ApplyWithCameraStress(m_post.resolved);
        m_renderer.UploadStorageImageRGBA16F(
            reinterpret_cast<const uint16_t*>(m_post.cpu.OutputBuffer()), w, h);
        m_post.dirty = false;
    }
}

bool Application::PrepareTrace(RenderMode effective)
{
    // Detect black-hole parameter edits (from the UI last frame) and restart the render,
    // so the change is not half-applied across the swept frame.
    SyncCameraVelocity();   // drop the timeline 4-velocity once the camera leaves the sample pose
    const bool bhChanged = Edited(m_bhEdits, SceneChangeKey(ToGpu(TracedBody())));
    if (bhChanged)
    {
        m_live.sparse.Invalidate();
        m_tile.Restart();
    }

    // A quality change restarts the full render.
    const FullQuality quality = EffectiveQuality(m_mode, JobActive());
    if (quality != m_mode.lastQuality)
    {
        m_mode.lastQuality = quality;
        if (effective == RenderMode::Full)
            m_tile.Restart();
    }
    const bool draft = (effective == RenderMode::Full) && quality == FullQuality::Draft;
    m_tile.SetSsaaOverride(draft ? 1 : 0);

    // Per-submission trace budget and composite suppression.
    m_tile.SetFrameBudgetMs(JobActive() ? (m_jobs.job.headless ? m_jobs.headlessBudgetMs : m_jobs.jobBudgetMs) : m_jobs.liveBudgetMs);
    m_tile.SetSuppressCompositeWhileTracing(JobActive());

    // Every BH-capable mode uploads the (possibly edited) parameters. The draft override
    // goes into the uploaded copy only, never into the UI params (that would trip the
    // change detection above).
    // (The sky-only pass reads them for the physical starfield.)
    const BlackHoleParams& cur = TracedBody();
    if (effective != RenderMode::SkyOnly || cur.skyProcedural)
    {
        BlackHoleParams up = cur;
        if (draft)
            up.ssaaSamples = 1;
        m_blackHole->Record(m_renderer.GetCurrentCmd(), up);
    }
    return bhChanged;
}

void Application::RenderJobFrameMinimized()
{
    // Same per-frame state handling as MainLoop, but nothing is presented.
    if (!m_renderer.BeginComputeFrame())
    {
        glfwWaitEventsTimeout(0.05);
        return;
    }
    JobPreFrame();
    if (!JobActive())
    {
        // The job finished in JobPreFrame (sequence end): submit the empty frame.
        m_renderer.EndComputeFrame();
        return;
    }

    const VkExtent2D ext = m_tile.GetExtent();
    m_scene.camera.SetTime(m_timer.ElapsedTime());
    m_scene.camera.SetResolution(Vec2(static_cast<float>(ext.width), static_cast<float>(ext.height)));
    const CameraData camData = m_scene.camera.GetCameraData(static_cast<double>(ext.width) / static_cast<double>(ext.height));

    if (CameraMoved(m_camMotion, camData.viewProj))
        m_tile.Restart();
    if (m_mode.lastEffectiveMode != RenderMode::Full)
    {
        m_live.sparse.Invalidate();
        m_tile.Restart();
        m_mode.lastEffectiveMode = RenderMode::Full;
    }
    UpdateUniverseNav();                // the starfield inputs, as in MainLoop
    PrepareTrace(RenderMode::Full);     // a minimised frame only exists while a job runs
    m_post.dirty = true;

    m_tile.Render(m_renderer.GetCurrentCmd(), camData);
    m_renderer.EndComputeFrame();
    JobPostFrame();
    ThrottleGpu();
}

} // namespace bhr
