// The desktop frame loop (MainLoop), the trace preparation shared by every traced frame, and
// the frame of a job whose window is minimised or hidden.

#include "Application.h"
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
    const bool headless = m_jobs.headless.kind != HeadlessRequest::Kind::None;
    long frameNo = 0;

    // One frame. poll = false when called from inside the OS's modal move/size loop,
    // which is already dispatching the events.
    auto frame = [&](bool poll) -> bool
    {
        if (poll)
            m_window.PollEvents();
        m_timer.Tick();

        // Headless captures must be reproducible: with input live, the mouse merely passing
        // over the capture window orbits the camera and every run frames something else.
        if (shotFrame < 0 && !headless)
            ProcessInput();
        AutosaveSettings();                 // no-op for scripted runs
        {
            // This frame's drivers -> the grade every chain uses (App/State/PostState.h).
            const bool fromTimeline = CurrentTelemetry() && !m_post.manualOverride;
            if (fromTimeline)
                EnsurePostTrack(m_post, m_timeline, TracedBody());
            ResolvePost(m_post, fromTimeline, m_player.sampleTime, static_cast<uint32_t>(frameNo));
        }

        // VR owns the whole frame (its own pacing, per-eye renderers, submission).
        if (m_vr->IsActive())
        {
            if (!RenderVRFrame(frameNo))
                return false;
            ++frameNo;
            return true;
        }

        // The final trace takes many frames, so wait for it to finish rather than
        // capturing a half-drawn frame; give up after a long while.
        if (shotFrame >= 0 && frameNo >= shotFrame && (shotPreview || m_tile.IsComplete() || frameNo > shotFrame + 20000))
        {
            SaveShownView("auto_shot.exr", "");
            if (EnvFlag("BHR_SHOT_RAW"))
                WriteCaptureExr("auto_shot_raw.exr", BuildScreenshotMetadata());
            return false;
        }
        ++frameNo;

        // Minimize: a minimized window has a 0x0 framebuffer. Do not build a
        // swapchain for it; pause (the trace resumes where it was on restore).
        {
            int fbw = 0, fbh = 0;
            glfwGetFramebufferSize(m_window.GetHandle(), &fbw, &fbh);
            // A hidden window (headless job without --show-window) is treated like a minimised
            // one while a job runs: trace and write without presenting anything.
            if (fbw == 0 || fbh == 0 || (m_window.IsHidden() && JobActive()))
            {
                // A background job keeps tracing without presenting.
                if (JobActive())
                    RenderJobFrameMinimized();
                else
                    glfwWaitEventsTimeout(0.05);
                return true;
            }
        }

        // Render lock: the window cannot be resized while the render is locked.
        {
            const bool locked = RenderLocked();
            if (locked != m_pacing.lockApplied)
            {
                glfwSetWindowAttrib(m_window.GetHandle(), GLFW_RESIZABLE, locked ? GLFW_FALSE : GLFW_TRUE);
                m_pacing.lockApplied = locked;
            }
        }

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
            m_imgui->NewFrame();
            DrawUI();
            m_imgui->Render(m_renderer.GetCurrentCmd(), m_renderer.GetCurrentImageView(), m_renderer.GetSwapchainExtent());
            m_renderer.EndFrame();
            return true;
        }

        // Timeline playback/recording and the render job pose the camera and the
        // params BEFORE the camera data is read, so this frame already uses them.
        if (shell::TimeAdvances(ShellState()))
            UpdateTimelinePlayback();
        JobPreFrame();

        auto extent = m_renderer.GetRenderExtent();
        double aspect = static_cast<double>(extent.width) / static_cast<double>(extent.height);

        m_scene.camera.SetTime(m_timer.ElapsedTime());
        m_scene.camera.SetResolution(Vec2(static_cast<float>(extent.width), static_cast<float>(extent.height)));
        CameraData camData = m_scene.camera.GetCameraData(aspect);

        bool cameraMoved = CameraMoved(m_camMotion, camData.viewProj);
        if (cameraMoved)
        {
            m_mode.quickFull = false;            // the view changed: back to the preview
            m_mode.lastChangeTime = glfwGetTime();
        }

        UpdateUniverseNav();
        m_far = UpdateFarTier(m_far, TracedBody(),
                              {.camPos = m_scene.camera.GetWorldPosition(), .forward = m_scene.camera.GetForward(),
                               .fovY = m_scene.camera.GetFovY(), .heightPx = extent.height, .aspect = aspect,
                               .tolerancePx = m_mode.farPixels});
        RenderMode effective = EffectiveMode(m_mode, ModeIn());

        // When auto-mode flips from Progressive -> Full (or vice versa),
        // invalidate the sparse accumulator so the next progressive pass
        // doesn't show stale temporal history from a different path.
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
                if (m_mode.lastEffectiveMode == RenderMode::Progressive && !cameraMoved)
                    m_tile.SeedFromImage(m_renderer.GetStorageImage(), pe.width == se.width ? se.width : 0u,
                                         pe.height == se.height ? se.height : 0u);
            }
            m_mode.lastEffectiveMode = effective;
        }
        // Any camera movement restarts the full render.
        if (effective == RenderMode::Full && cameraMoved)
            m_tile.Restart();

        // Unloaded tier: the hole cannot change a pixel, so the preview tracer's
        // per-pixel targets are freed until the camera comes back.
        SetTracerUnloaded(effective == RenderMode::SkyOnly && m_mode.renderMode == RenderMode::Progressive &&
                          m_far.tier >= 2);

        // Detect black-hole parameter edits (from the UI last frame) and restart
        // the render so the change isn't half-applied across the swept frame.
        const bool bhChanged = PrepareTrace(effective);
        if (bhChanged)
        {
            m_mode.quickFull = false;            // a parameter changed: back to the preview
            m_mode.lastChangeTime = glfwGetTime();
        }

        // CPU post-process: mark the grade stale on any change.
        // TileRenderer keeps its Normal composite (live preview) until a fresh
        // grade has actually been uploaded; only then does it yield the view.
        if (cameraMoved || bhChanged)
            m_post.dirty = true;
        const bool postOwnsNormal =
            m_post.cpuEnabled && !m_post.dirty &&
            effective == RenderMode::Full &&
            m_tile.GetDebugView() == TileRenderer::DebugView::Normal &&
            m_tile.IsComplete();
        // The GPU grade of the full render while it traces (and after, until a CPU grade
        // owns the view): the same chain as the preview, reading the tile HDR.
        const bool fullLive =
            m_post.livePostEnabled && m_live.livePostReady && !headless && !postOwnsNormal &&
            effective == RenderMode::Full &&
            m_tile.GetDebugView() == TileRenderer::DebugView::Normal;
        m_tile.SetSkipNormalComposite(postOwnsNormal || fullLive);
        GpuPostChain* shownPost = nullptr;
        bool pictureChanged = cameraMoved || bhChanged;   // advances the output dither's seed

        switch (effective)
        {
            case RenderMode::SkyOnly:
            {
                // Far tier: the hole is unresolved but still lenses the stars beside it.
                // The explicit "sky only" render mode stays a plain flat-space sky.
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
                if (cameraMoved || bhChanged || !m_live.skyOnlyDrawn)
                {
                    m_renderer.DispatchSky(camData);
                    m_live.skyOnlyDrawn = pictureChanged = true;
                }
                break;
            }
            case RenderMode::Progressive:
            {
                m_live.sparse.SetPreviewSteps(static_cast<uint32_t>(std::clamp(m_live.previewSteps, 16, 4096)));
                m_live.sparse.SetWeakFieldImpact(-1.0f);   // closed-form far field, quarter-pixel accurate
                m_live.sparse.SetFarCamera(glm::length(m_scene.camera.GetWorldPosition() - TracedBody().center)
                                      > static_cast<double>(SparseRenderer::kFloat32MaxRadius));
                // The preview refines to one ray per pixel and then repeats itself: nothing
                // accumulates over time. Once two full-density frames are on screen and
                // nothing has changed, stop tracing and keep showing the picture.
                const bool changed = cameraMoved || bhChanged || m_live.sparse.NeedsReset() || !(m_live.previewHold || Paused());
                const bool settled = !changed && m_live.previewFullFrames >= 2;
                if (!settled)
                {
                    m_live.sparse.Render(m_renderer.GetCurrentCmd(), camData, cameraMoved);
                    m_live.previewFullFrames = (!cameraMoved && m_live.sparse.GetDensity() >= 1.0f) ? m_live.previewFullFrames + 1 : 0;
                }
                m_live.previewSettled = settled;
                pictureChanged |= !settled;
                if (m_post.livePostEnabled && m_live.livePostReady)
                {
                    shownPost = &m_live.livePost;
                    // The post chain only has to run again when its input or its settings
                    // changed (film grain changes every frame by design, except while paused:
                    // Esc leaves the GPU idle).
                    const bool postChanged = !settled || (post::PostIsTemporal(m_post.resolved) && !Paused()) || !m_live.livePostValid
                                          || !(m_post.resolved == m_live.livePostLast);
                    if (postChanged)
                    {
                        m_live.livePost.Record(m_renderer.GetCurrentCmd(), extent, m_post.resolved, static_cast<uint32_t>(frameNo));
                        m_live.livePostLast = m_post.resolved;
                        m_live.livePostValid = pictureChanged = true;
                    }
                }
                else
                    m_live.livePostValid = false;
                break;
            }
            case RenderMode::Full:
            {
                // Esc pauses a quick render too (it carries on when the menu closes); a job
                // runs on regardless.
                const bool traceNow = !Paused() || JobActive();
                pictureChanged |= traceNow && !m_tile.IsComplete();
                if (traceNow)
                    m_tile.Render(m_renderer.GetCurrentCmd(), camData);
                if (fullLive)
                {
                    shownPost = &m_live.fullPost;
                    // Re-grade while the trace still adds to the image, or when the grade changed.
                    const bool postChanged = (!m_tile.IsComplete() && traceNow) || (post::PostIsTemporal(m_post.resolved) && traceNow)
                                          || !m_live.fullPostValid
                                          || !(m_post.resolved == m_live.fullPostLast);
                    if (postChanged)
                    {
                        m_live.fullPost.Record(m_renderer.GetCurrentCmd(), extent, m_post.resolved, static_cast<uint32_t>(frameNo));
                        m_live.fullPostLast  = m_post.resolved;
                        m_live.fullPostValid = pictureChanged = true;
                    }
                }
                else
                    m_live.fullPostValid = false;
                break;
            }
        }
        m_live.shownPost = shownPost;
        PresentView(effective, pictureChanged);   // App/Present.cpp

        m_imgui->NewFrame();
        DrawUI(/*jobOverlayOnly=*/headless);
        m_imgui->Render(
            m_renderer.GetCurrentCmd(),
            m_renderer.GetCurrentImageView(),
            m_renderer.GetSwapchainExtent()      // the GUI is window sized; 'extent' is the render size
        );

        m_renderer.EndFrame();
        LimitFrameRate();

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
            && effective == RenderMode::Full
            && m_tile.GetDebugView() == TileRenderer::DebugView::Normal
            && m_tile.IsComplete()
            && m_post.cpu.Width() == extent.width && m_post.cpu.Height() == extent.height)
        {
            const uint32_t w = extent.width, h = extent.height;
            auto linear = m_renderer.ReadbackImageRGBA16F(m_tile.GetHdrColorImage(), w, h);
            if (linear.empty())     // readback failed: keep the buffer's previous content
                linear.assign(static_cast<size_t>(w) * h * 4, 0);
            std::memcpy(m_post.cpu.InputBuffer(), linear.data(),
                        static_cast<size_t>(w) * h * 4 * sizeof(uint16_t));
            m_post.resolved.frameIndex = static_cast<uint32_t>(frameNo);
            m_post.cpu.ApplyWithCameraStress(m_post.resolved);
            m_renderer.UploadStorageImageRGBA16F(
                reinterpret_cast<const uint16_t*>(m_post.cpu.OutputBuffer()), w, h);
            m_post.dirty = false;
        }

        // GPU duty cycle: leave the GPU idle for part of every frame during a job.
        ThrottleGpu();
        return true;
    };

    // Windows runs its own modal loop while the window is dragged or resized; the
    // window calls back into one frame from there so the view keeps rendering.
    m_window.SetModalFrame([&] { frame(false); });
    while (!m_window.ShouldClose())
        if (!frame(true))
            break;
    m_window.SetModalFrame(nullptr);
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
