// The desktop frame loop: MainLoop runs Frame, which is a fixed sequence of steps (begin,
// capture, minimised, lock, begin GPU frame, playback and job, BuildView, mode change,
// PrepareTrace, RecordView, PresentView, GUI, end, after-submit work, throttle). Also the
// trace preparation shared by every traced frame and the frame of a job whose window is
// minimised or hidden.

#include "Application.h"
#include "FrameView.h"
#include "Frame/FarProbe.h"
#include "Frame/FramePacing.h"
#include "Frame/FramePrepare.h"
#include "Frame/FramePresent.h"
#include "Frame/FrameRecord.h"
#include "Frame/TracerDeps.h"
#include "FlatSpace/SkyRenderer.h"
#include "BlackHole/BlackHoleRenderer.h"
#include "UI/ImGuiBackend.h"
#include "VR/VRSystem.h"
#include "Utils/Env.h"
#include "Utils/Log.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <thread>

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
    ApplyRenderLock(m_pacing, m_window, RenderLocked());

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

    const VkExtent2D extent = m_renderer.GetRenderExtent();
    FrameView view = BuildView({m_scene.camera, m_camMotion, m_mode, m_far}, TracedBody(),
                               {.width = extent.width, .height = extent.height, .clockNow = clock.now,
                                .wallNow = glfwGetTime(), .mode = ModeIn(), .headless = headless, .paused = Paused()});
    UpdateUniverseNav(m_scene, TracedBody(), m_nearStars, m_nearStarsOn);
    const TracerDeps deps{m_renderer, *m_blackHole, *m_sky};
    ApplyModeChange({m_mode, m_live, m_tile, m_renderer}, view);
    SetTracerUnloaded(deps, m_live, m_farProbe, WantTracerUnloaded(view.effective, m_mode.renderMode, m_far.tier));

    // Detect black-hole parameter edits (from the UI last frame) and restart
    // the render so the change isn't half-applied across the swept frame.
    SyncCameraVelocity();   // drop the timeline 4-velocity once the camera leaves the sample pose
    view.paramsChanged = PrepareTrace({m_bhEdits, m_mode, m_live.sparse, m_tile, m_jobs, *m_blackHole, m_renderer},
                                      TracedBody(), view.effective);
    if (view.paramsChanged)
    {
        m_mode.quickFull = false;            // a parameter changed: back to the preview
        m_mode.lastChangeTime = glfwGetTime();
    }

    if (view.effective == RenderMode::SkyOnly)
        UpdateSkyLens({deps, m_farProbe, m_live}, TracedBody(), m_scene.camera, m_mode.renderMode, view.height,
                      glfwGetTime());
    const bool pictureChanged = RecordView({m_renderer, m_live, m_tile, m_post}, view, clock.frameNo);
    PresentView({m_renderer, m_live, m_tile}, view.effective, pictureChanged);
    DrawUiStep(/*jobOverlayOnly=*/headless);

    m_renderer.EndFrame();
    LimitFrameRate(m_pacing, JobActive() || m_vr->IsActive());
    EndFrameStep(view, clock);

    // GPU duty cycle: leave the GPU idle for part of every frame during a job.
    ThrottleGpu(m_jobs, m_tile);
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

    CpuGradeStep({m_post, m_tile, m_renderer}, view, clock.frameNo);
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
    UpdateUniverseNav(m_scene, TracedBody(), m_nearStars, m_nearStarsOn);   // the starfield inputs, as in Frame
    SyncCameraVelocity();
    (void)PrepareTrace({m_bhEdits, m_mode, m_live.sparse, m_tile, m_jobs, *m_blackHole, m_renderer}, TracedBody(),
                       RenderMode::Full);   // a minimised frame only exists while a job runs
    m_post.dirty = true;

    m_tile.Render(m_renderer.GetCurrentCmd(), camData);
    m_renderer.EndComputeFrame();
    JobPostFrame();
    ThrottleGpu(m_jobs, m_tile);
}

// ---- The frame's steps as free functions over their contexts ----

// Render lock: the window cannot be resized while the render is locked.
void ApplyRenderLock(WindowPacing& pacing, Window& window, bool locked)
{
    if (locked != pacing.lockApplied)
    {
        glfwSetWindowAttrib(window.GetHandle(), GLFW_RESIZABLE, locked ? GLFW_FALSE : GLFW_TRUE);
        pacing.lockApplied = locked;
    }
}

FrameView BuildView(const ViewCtx& c, const BlackHoleParams& body, const ViewInputs& in)
{
    FrameView v;
    v.width    = in.width;
    v.height   = in.height;
    v.aspect   = static_cast<double>(in.width) / static_cast<double>(in.height);
    v.headless = in.headless;

    c.camera.SetTime(static_cast<float>(in.clockNow));
    c.camera.SetResolution(Vec2(static_cast<float>(in.width), static_cast<float>(in.height)));
    v.cam = c.camera.GetCameraData(v.aspect);

    v.cameraMoved = CameraMoved(c.motion, v.cam.viewProj);
    if (v.cameraMoved)
    {
        c.mode.quickFull = false;            // the view changed: back to the preview
        c.mode.lastChangeTime = in.wallNow;
    }

    v.fovY = c.camera.GetFovY();
    c.farTier = UpdateFarTier(c.farTier, body,
                              {.camPos = c.camera.GetWorldPosition(), .forward = c.camera.GetForward(),
                               .fovY = v.fovY, .heightPx = in.height, .aspect = v.aspect,
                               .tolerancePx = c.mode.farPixels});
    v.farTier   = c.farTier;
    ModeInputs mode = in.mode;
    mode.farTier = c.farTier.tier;
    mode.now     = in.wallNow;
    v.effective = EffectiveMode(c.mode, mode);
    v.relPos    = body.center - c.camera.GetWorldPosition();
    v.jobActive = in.mode.jobActive;
    v.paused    = in.paused;
    v.vrActive  = false;                     // VR frames go through RenderVRFrame
    return v;
}

void UpdateUniverseNav(Scene& scene, BlackHoleParams& bp, NearStarStream& nearStars, bool nearStarsOn)
{
    SyncNav(scene, bp);
    bp.starfieldObserverPc = scene.nav.HoleRelative() / scene.nav.UnitsPerPc();

    // The generated stars around the camera replace the starfield's own inside their radius.
    bp.starfieldNearAddress = 0;
    bp.starfieldNearRadiusPc = 0.0f;
    bp.starfieldNearBins = 0;
    if (bp.skyProcedural && nearStars.Ready() && nearStarsOn)
    {
        double radius = 0.0;
        static const universe::Galaxy mw = universe::MilkyWay();   // constant: built once
        const uint64_t addr = nearStars.Update(mw, scene.nav.GalaxyModelPositionPc(),
                                                 scene.nav.GalaxyToTierMatrix(), radius);
        static const bool nearDebug = EnvFlag("BHR_NEAR_DEBUG");
        if (nearDebug)
        {
            static bool once = false;       // one line per run, not one per frame
            if (!once && nearStars.LastCount() > 0)
            {
                once = true;
                const DVec3 cm = scene.nav.GalaxyModelPositionPc();
                LOG_INFO("near stars: camera model pc ({:.9g} {:.9g} {:.9g}), {} stars within {} pc, nearest {:.4g} pc",
                         cm.x, cm.y, cm.z, nearStars.LastCount(), radius, nearStars.NearestPc());
            }
        }
        if (addr != 0 && radius > 0.0)
        {
            bp.starfieldNearAddress  = addr;
            bp.starfieldNearRadiusPc = static_cast<float>(radius);
            bp.starfieldNearBins     = universe::kNearStarBins;
        }
    }
}


// When auto-mode flips from Progressive -> Full (or vice versa), invalidate the sparse
// accumulator so the next progressive pass doesn't show stale temporal history from a
// different path.
void ApplyModeChange(const ModeChangeCtx& c, const FrameView& view)
{
    const RenderMode effective = view.effective;
    if (effective != c.mode.lastEffectiveMode)
    {
        c.live.previewFullFrames = 0;
        c.live.skyOnlyDrawn = false;
        c.live.sparse.Invalidate();
        if (effective == RenderMode::Full)
        {
            c.tile.Restart();   // begin the trace under the picture that was on screen
            const VkExtent2D pe = c.live.sparse.GetActiveExtent();
            const VkExtent2D se = c.renderer.GetRenderExtent();
            if (c.mode.lastEffectiveMode == RenderMode::Progressive && !view.cameraMoved)
                c.tile.SeedFromImage(c.renderer.GetStorageImage(), pe.width == se.width ? se.width : 0u,
                                     pe.height == se.height ? se.height : 0u);
        }
        c.mode.lastEffectiveMode = effective;
    }
    // Any camera movement restarts the full render.
    if (effective == RenderMode::Full && view.cameraMoved)
        c.tile.Restart();
}

bool PrepareTrace(const PrepareCtx& c, const BlackHoleParams& body, RenderMode effective)
{
    // Detect black-hole parameter edits (from the UI last frame) and restart the render,
    // so the change is not half-applied across the swept frame.
    const bool bhChanged = Edited(c.bhEdits, SceneChangeKey(ToGpu(body)));
    if (bhChanged)
    {
        c.preview.Invalidate();
        c.tile.Restart();
    }

    // A quality change restarts the full render.
    const FullQuality quality = EffectiveQuality(c.mode, c.jobs.Active());
    if (quality != c.mode.lastQuality)
    {
        c.mode.lastQuality = quality;
        if (effective == RenderMode::Full)
            c.tile.Restart();
    }
    const bool draft = (effective == RenderMode::Full) && quality == FullQuality::Draft;
    c.tile.SetSsaaOverride(draft ? 1 : 0);

    // Per-submission trace budget and composite suppression.
    c.tile.SetFrameBudgetMs(c.jobs.TraceBudgetMs());
    c.tile.SetSuppressCompositeWhileTracing(c.jobs.Active());

    // Every BH-capable mode uploads the (possibly edited) parameters. The draft override
    // goes into the uploaded copy only, never into the UI params (that would trip the
    // change detection above).
    // (The sky-only pass reads them for the physical starfield.)
    if (effective != RenderMode::SkyOnly || body.skyProcedural)
    {
        BlackHoleParams up = body;
        if (draft)
            up.ssaaSamples = 1;
        c.blackHole.Record(c.renderer.GetCurrentCmd(), up);
    }
    return bhChanged;
}

namespace {

// Far tier: the hole is unresolved but still lenses the stars beside it (UpdateSkyLens).
bool RecordSkyOnly(const RecordCtx& c, const FrameView& view)
{
    // UpdateSkyLens re-measures the lensed point only when its inputs moved, so it is the
    // one thing that can change the picture with the camera still.
    if (view.cameraMoved || view.paramsChanged || !c.live.skyOnlyDrawn)
    {
        c.renderer.DispatchSky(view.cam);
        c.live.skyOnlyDrawn = true;
        return true;
    }
    return false;
}

bool RecordPreview(const RecordCtx& c, const FrameView& view, uint64_t frameNo)
{
    LiveView& live = c.live;
    const VkCommandBuffer cmd = c.renderer.GetCurrentCmd();
    live.sparse.SetPreviewSteps(static_cast<uint32_t>(std::clamp(live.set.previewSteps, 16, 4096)));
    live.sparse.SetWeakFieldImpact(-1.0f);   // closed-form far field, quarter-pixel accurate
    live.sparse.SetFarCamera(glm::length(view.relPos) > static_cast<double>(SparseRenderer::kFloat32MaxRadius));
    // The preview refines to one ray per pixel and then repeats itself: nothing
    // accumulates over time. Once two full-density frames are on screen and
    // nothing has changed, stop tracing and keep showing the picture.
    const bool changed = view.cameraMoved || view.paramsChanged || live.sparse.NeedsReset() || !(live.set.previewHold || view.paused);
    const bool settled = !changed && live.previewFullFrames >= 2;
    if (!settled)
    {
        live.sparse.Render(cmd, view.cam, view.cameraMoved);
        live.previewFullFrames = (!view.cameraMoved && live.sparse.GetDensity() >= 1.0f) ? live.previewFullFrames + 1 : 0;
    }
    live.previewSettled = settled;
    bool pictureChanged = !settled;
    if (c.post.livePostEnabled && live.livePostReady)
    {
        live.shownPost = &live.livePost;
        // The post chain only has to run again when its input or its settings
        // changed (film grain changes every frame by design, except while paused:
        // Esc leaves the GPU idle).
        const bool postChanged = !settled || (post::PostIsTemporal(c.post.resolved) && !view.paused) || !live.livePostValid
                              || !(c.post.resolved == live.livePostLast);
        if (postChanged)
        {
            live.livePost.Record(cmd, {view.width, view.height}, c.post.resolved, static_cast<uint32_t>(frameNo));
            live.livePostLast = c.post.resolved;
            live.livePostValid = pictureChanged = true;
        }
    }
    else
        live.livePostValid = false;
    return pictureChanged;
}

bool RecordFull(const RecordCtx& c, const FrameView& view, uint64_t frameNo, bool fullLive)
{
    LiveView& live = c.live;
    const VkCommandBuffer cmd = c.renderer.GetCurrentCmd();
    // Esc pauses a quick render too (it carries on when the menu closes); a job
    // runs on regardless.
    const bool traceNow = !view.paused || view.jobActive;
    bool pictureChanged = traceNow && !c.tile.IsComplete();
    if (traceNow)
        c.tile.Render(cmd, view.cam);
    if (fullLive)
    {
        live.shownPost = &live.fullPost;
        // Re-grade while the trace still adds to the image, or when the grade changed.
        const bool postChanged = (!c.tile.IsComplete() && traceNow) || (post::PostIsTemporal(c.post.resolved) && traceNow)
                              || !live.fullPostValid
                              || !(c.post.resolved == live.fullPostLast);
        if (postChanged)
        {
            live.fullPost.Record(cmd, {view.width, view.height}, c.post.resolved, static_cast<uint32_t>(frameNo));
            live.fullPostLast  = c.post.resolved;
            live.fullPostValid = pictureChanged = true;
        }
    }
    else
        live.fullPostValid = false;
    return pictureChanged;
}

} // namespace

// Records the frame's trace and its GPU grade. True when the picture changed (advances the
// output dither's seed).
bool RecordView(const RecordCtx& c, const FrameView& view, uint64_t frameNo)
{
    // CPU post-process: mark the grade stale on any change.
    // TileRenderer keeps its Normal composite (live preview) until a fresh
    // grade has actually been uploaded; only then does it yield the view.
    if (view.cameraMoved || view.paramsChanged)
        c.post.dirty = true;
    const bool postOwnsNormal =
        c.post.cpuEnabled && !c.post.dirty &&
        view.effective == RenderMode::Full &&
        c.tile.GetDebugView() == TileRenderer::DebugView::Normal &&
        c.tile.IsComplete();
    // The GPU grade of the full render while it traces (and after, until a CPU grade
    // owns the view): the same chain as the preview, reading the tile HDR.
    const bool fullLive =
        c.post.livePostEnabled && c.live.livePostReady && !view.headless && !postOwnsNormal &&
        view.effective == RenderMode::Full &&
        c.tile.GetDebugView() == TileRenderer::DebugView::Normal;
    c.tile.SetSkipNormalComposite(postOwnsNormal || fullLive);
    c.live.shownPost = nullptr;
    bool pictureChanged = view.cameraMoved || view.paramsChanged;

    switch (view.effective)
    {
        case RenderMode::SkyOnly:     pictureChanged |= RecordSkyOnly(c, view); break;
        case RenderMode::Progressive: pictureChanged |= RecordPreview(c, view, frameNo); break;
        case RenderMode::Full:        pictureChanged |= RecordFull(c, view, frameNo, fullLive); break;
    }
    return pictureChanged;
}

// After submit: the CPU grade of the converged full render. Done after submit (device idle)
// so hdrColor holds the converged result; presented next frame and kept because TileRenderer
// then skips its Normal composite. Runs once per convergence (post.dirty), not per frame.
void CpuGradeStep(const CpuGradeCtx& c, const FrameView& view, uint64_t frameNo)
{
    PostState& post = c.post;
    if (post.cpuEnabled && post.dirty
        && view.effective == RenderMode::Full
        && c.tile.GetDebugView() == TileRenderer::DebugView::Normal
        && c.tile.IsComplete()
        && post.cpu.Width() == view.width && post.cpu.Height() == view.height)
    {
        const uint32_t w = view.width, h = view.height;
        auto linear = c.renderer.ReadbackImageRGBA16F(c.tile.GetHdrColorImage(), w, h);
        if (linear.empty())     // readback failed: keep the buffer's previous content
            linear.assign(static_cast<size_t>(w) * h * 4, 0);
        std::memcpy(post.cpu.InputBuffer(), linear.data(),
                    static_cast<size_t>(w) * h * 4 * sizeof(uint16_t));
        post.resolved.frameIndex = static_cast<uint32_t>(frameNo);
        post.cpu.ApplyWithCameraStress(post.resolved);
        c.renderer.UploadStorageImageRGBA16F(
            reinterpret_cast<const uint16_t*>(post.cpu.OutputBuffer()), w, h);
        post.dirty = false;
    }
}

// GPU duty cycle: Windows has no hard GPU share cap, so a job leaves the GPU idle for part of
// every frame: the loop period is stretched to gpuMs / duty (JobThrottleSleepMs).
void ThrottleGpu(const JobRunner& jobs, const TileRenderer& tile)
{
    if (!jobs.Active())
        return;
    const double elapsedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - jobs.job.start).count();
    const double sleepMs = JobThrottleSleepMs(jobs.dutyCycle, tile.GetTraceMsPerFrame(), tile.GetPredictedMsLastFrame(),
                                              tile.GetGpuMsTotal() - jobs.job.gpuMsBase, elapsedMs);
    if (sleepMs > 0.5)
        std::this_thread::sleep_for(std::chrono::microseconds(static_cast<int64_t>(sleepMs * 1000.0)));
}

} // namespace bhr
