// The VR frame (RenderVRFrame) and its steps: the governor's cost measurement, both eyes'
// trace, grade and display pass, the copy into the compositor's images, the desktop mirror,
// the submit, the stats log and the eye capture.

#include "App/Application.h"
#include "App/AppParts.h"
#include "App/Frame/FramePrepare.h"
#include "App/Frame/FramePresent.h"
#include "BlackHole/RedshiftCull.h"
#include "Trace/TracedBodyGpu.h"
#include "UI/ImGuiBackend.h"
#include "VR/VRSystem.h"
#include "Utils/Env.h"
#include "Renderer/VkHelpers.h"
#include "Assets/ExrWriter.h"
#include "Utils/Log.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

namespace bhr {

namespace {

void Barrier(VkCommandBuffer cmd, VkImage image,
             VkImageLayout oldLayout, VkImageLayout newLayout,
             VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
             VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess)
{
    CmdImageBarrier(cmd, image, oldLayout, newLayout, srcStage, srcAccess, dstStage, dstAccess);
}

double NowSeconds()
{
    using Clock = std::chrono::steady_clock;
    return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
}

// Every resolution level's lens kernel is asked for ahead (at the start and after a settings
// change), so that a level switch only picks another one.
void PrepareLensKernels(VkCommandBuffer cmd, VrState& vrs, const post::PostProcessSettings& s, int levelInUse)
{
    if (s.bloomEnable && s.bloomMode == post::PostProcessSettings::BloomMode::Lens)
    {
        // The level in use last: the last asked for is built first.
        for (int i = 1; i <= static_cast<int>(kVrLevels.size()); ++i)
        {
            const int       level = (levelInUse + i) % static_cast<int>(kVrLevels.size());
            const VrEyeSize size  = VrLevelSize(level, {vrs.eyeExtent.width, vrs.eyeExtent.height});
            vrs.lensKernels->Prepare(s, static_cast<int>(post::BloomMipDim(size.width, 0)),
                                    static_cast<int>(post::BloomMipDim(size.height, 0)));
        }
    }
    vrs.lensKernels->Poll(cmd);
}

} // namespace

void Application::UpdateVRQuality()
{
    VrFrameCost cost;
    cost.wallMs = m_timer.DeltaTime() * 1000.0f;
    // What the frame cost, rather than how far apart the compositor let the frames be (see
    // StepGovernor). The previous frame's timestamps are complete here: the loop is serial.
    if (cost.wallMs > 0.0f)
        cost.timed = m_vrGov.lastSubmitted
                  && m_renderer->GetTimestamps().SlotSpanMs(m_renderer->GetDevice(), m_vrGov.lastSlot, cost.gpuMs);
    // BHR_VR_BUDGET=<0..1> pins the budget (governor off): for measuring cost.
    if (double pin = 0.0; EnvNumber("BHR_VR_BUDGET", pin))
        cost.pinnedBudget = pin;
    if (const auto size = StepGovernor(m_vrGov, cost, {m_vrs->eyeExtent.width, m_vrs->eyeExtent.height}))
        m_vrs->activeExtent = {size->width, size->height};
}

bool Application::RenderVRFrame(long frameNo)
{
    m_vr->PollEvents();
    if (m_vr->QuitRequested())
        return false;

    // Pacing. WaitGetPoses blocks until the compositor wants a frame and latches
    // the head pose for it; the GPU keeps working on the previous frame meanwhile.
    // Then let that previous frame finish before recording the next. The camera and
    // hole UBOs are now recorded into the command buffer, but the single frame in
    // flight is still relied on by host-side work done before BeginFrame's fence wait:
    // UpdateUniverseNav writes the near-star slot ring (safe only with at most two frames
    // in flight), RenderVRPanel destroys and recreates the panel image on a resize, and
    // the panel's first barrier does not wait for the compositor's read of the last
    // frame. It also makes the previous frame's timestamps complete for the governor.
    // Whether overlapping frames would judder against the compositor's pacing cannot be
    // checked without a headset; until it is, the wait stays.
    m_vr->WaitGetPoses();
    m_renderer->WaitQueueIdle();
    const double recordStart = NowSeconds();     // the CPU part of this frame's cost starts here
    UpdateVRQuality();

    if (!m_vrs->recentered)
        RecenterVR();
    if (!m_flight.on)                    // saved settings may have switched it off: the headset flies on thrusters
        m_flight.SetEnabled(true);
    UpdateVRControls();
    SyncCameraVelocity();
    UpdateUniverseNav(m_scene, TracedBody(), *m_nearStars, m_nearStarsOn);                 // star parallax and the near stars follow the headset too

    if (!m_renderer->BeginFrame())
    {
        m_vrGov.lastSubmitted = false;
        if (m_renderer->WasResized())
            HandleResize();
        return true;
    }
    m_vrGov.lastSlot = m_renderer->FrameIndex();

    VkCommandBuffer  cmd    = m_renderer->GetCurrentCmd();
    // Recorded into the frame (like the desktop path), not a host write: correct even
    // without the queue-idle wait above.
    m_bodyGpu->Record(cmd, TracedBody());
    const VkExtent2D active = m_vrs->activeExtent;
    const bool postOn = RecordVrEyes(cmd, active);

    CopyVrEyesToSubmit(cmd, active);
    const VkExtent2D window = m_renderer->GetSwapchainExtent();
    MirrorVrEyes(active, window);

    // The headset pointer is queued after the window's own input, so it wins while it is on a panel.
    struct PointerFeed { VrState* vrs; bool drawCursor; } feed{m_vrs.get(), !m_vr->PointerVisualsAvailable()};
    m_imgui->NewFrame([](void* p) {
        auto& f = *static_cast<PointerFeed*>(p);
        const vrpanel::HandOutput& owner = f.vrs->handOut[f.vrs->mouseOwner & 1];
        ui::FeedVrPointer(f.vrs->mouse, owner.onPanel ? &owner : nullptr, f.vrs->panelExtent.width, f.vrs->panelExtent.height, f.drawCursor);
    }, &feed);
    DrawUI();
    m_imgui->Render(cmd, m_renderer->GetCurrentImageView(), window);
    RenderVRPanel(cmd, window);

    m_renderer->EndFrame();
    m_vrGov.cpuMs         = static_cast<float>((NowSeconds() - recordStart) * 1000.0);
    m_vrGov.lastSubmitted = true;

    SubmitVrEyes(active);

    LogVrStats(active);
    // BHR_VR_SHOT=<frame>: write both eyes' traced HDR (linear EXR) and exit.
    static const long shotFrame = [] { long f = -1; EnvNumber("BHR_VR_SHOT", f, 0.0, 2e9); return f; }();
    if (shotFrame >= 0 && frameNo >= shotFrame)
    {
        CaptureVrEyes(active, postOn);
        return false;
    }

    return true;
}

// Both eyes' trace, optional GPU grade and display pass. True when the grade ran (the
// display pass then copies the graded image).
bool Application::RecordVrEyes(VkCommandBuffer cmd, VkExtent2D active)
{
    auto& stamps = m_renderer->GetTimestampsMut();

    stamps.WriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, "VRBegin");
    // Both eyes' trace dispatches are recorded back to back (no barrier between)
    // so the GPU overlaps them: see SparseRenderer::RenderBegin.
    // The view centre of the ray falloff is the head's forward, the same world direction for
    // both eyes, so the two thin out alike.
    Foveation fovea{.innerDeg = m_vrs->set.foveaInnerDeg, .widthDeg = m_vrs->set.foveaWidthDeg};
    if (DVec3 fwd, right, up; m_vrs->set.foveated && VrHeadBasis(fwd, right, up))
    {
        fovea.axis        = Vec3(fwd);
        fovea.edgeDensity = m_vrs->set.foveaEdge;
    }
    // Rays redshifted out of sight (a fast ship) are not traced. With post FX off the eyes are
    // shown at the fixed display exposure; the grade's exposure is not known here, so then only
    // what rounds to zero in the eye image is dropped.
    const float cullPt = RedshiftCullPt(ToGpu(TracedBody()), m_post.livePostEnabled
                                            ? kRedshiftCullExactEps
                                            : RedshiftCullDisplayEps(m_tile->GetExposureEV()));
    for (int eye = 0; eye < 2; ++eye)
    {
        m_vrs->sparse[eye].SetRedshiftCull(cullPt);
        m_vrs->sparse[eye].SetFoveation(fovea);
        m_vrs->sparse[eye].SetActiveExtent(active.width, active.height);
        // With the weak-field split on, far rays are always drawn and the near
        // density thins the integrated ones; with it off, every ray is integrated
        // and the plain sample density has to do the thinning.
        m_vrs->sparse[eye].SetFixedDensity(m_vrGov.density);
        m_vrs->sparse[eye].SetNearDensity(m_vrGov.density);
        m_vrs->sparse[eye].SetWeakFieldImpact(m_vrs->set.weakFieldM);
        m_vrs->sparse[eye].SetPreviewSteps(static_cast<uint32_t>(std::max(m_vrs->set.maxSteps, 8)));
        m_vrs->sparse[eye].RenderBegin(cmd, BuildVREyeCamera(eye, active), /*cameraMoved=*/true);
    }
    for (int eye = 0; eye < 2; ++eye)
        m_vrs->sparse[eye].RenderTrace(cmd);
    stamps.WriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, "VR trace");
    for (int eye = 0; eye < 2; ++eye)
        m_vrs->sparse[eye].RenderEnd(cmd);
    stamps.WriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, "VR resolve");

    // Optional post-FX: grade each eye's HDR into its post image, which then
    // takes the HDR image's place as the source of everything below.
    const bool postOn = m_post.livePostEnabled;
    ++m_vrs->frameCounter;
    if (postOn)
    {
        PrepareLensKernels(cmd, *m_vrs, m_post.resolved, m_vrGov.level);
        for (int eye = 0; eye < 2; ++eye)
            m_vrs->post[eye].Record(cmd, active, m_post.resolved, m_vrs->frameCounter);
        stamps.WriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, "VR post FX");
    }

    // The display pass, out of place, into each eye's display image (left in
    // TRANSFER_SRC_OPTIMAL): post off, exposure + Reinhard as the desktop preview (source 0);
    // post on, a copy of the graded image (source 1). Both with the output dither, a new
    // pattern every frame (the head always moves) and a different one per eye.
    for (int eye = 0; eye < 2; ++eye)
        m_vrs->display[eye].Record(cmd, active,
                                  {.transform      = postOn ? DisplayTransform::Passthrough : DisplayTransform::ExposureReinhard,
                                   .exposureEV     = m_tile->GetExposureEV(),
                                   .ditherStrength = DitherStrength(m_live->set, /*eightBitOutput=*/true),
                                   .ditherSeed     = m_vrs->frameCounter * 2u + static_cast<uint32_t>(eye)},
                                  postOn ? 1 : 0);

    return postOn;
}

void Application::CopyVrEyesToSubmit(VkCommandBuffer cmd, VkExtent2D active)
{
    // Traced sub-rectangle -> the top-left of the submit image, 1:1 (sRGB encode only). The
    // compositor is told which rectangle that is (texture bounds, Submit below) and resamples
    // it once for its lens distortion, instead of a linear upscale here and a second resample
    // there. One more column and row repeat the edge, so the compositor's bilinear taps at the
    // bounds' edge read the picture, not an old frame.
    const auto aw = static_cast<int32_t>(active.width), ah = static_cast<int32_t>(active.height);
    const auto ew = static_cast<int32_t>(m_vrs->eyeExtent.width), eh = static_cast<int32_t>(m_vrs->eyeExtent.height);
    for (int eye = 0; eye < 2; ++eye)
    {
        // The display pass's image holds this eye's final display-referred linear picture.
        const VkImage hdr    = m_vrs->display[eye].GetImage();
        const VkImage submit = m_vrs->eyeSubmit[eye].GetImage();
        // Only the active rectangle (and its edge copy) is written; what lies outside is
        // never shown, so the old contents can be discarded. After the compositor's and the
        // mirror's reads of the last frame.
        Barrier(cmd, submit, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_SHADER_READ_BIT,
                VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);

        // src rectangle -> dst rectangle, same size (nearest: a copy with the sRGB encode).
        VkImageBlit2 regions[4]{};
        uint32_t     n = 0;
        auto add = [&](int32_t sx0, int32_t sy0, int32_t sx1, int32_t sy1, int32_t dx, int32_t dy) {
            VkImageBlit2& r = regions[n++];
            r.sType = VK_STRUCTURE_TYPE_IMAGE_BLIT_2;
            r.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            r.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            r.srcOffsets[0] = {sx0, sy0, 0};
            r.srcOffsets[1] = {sx1, sy1, 1};
            r.dstOffsets[0] = {dx, dy, 0};
            r.dstOffsets[1] = {dx + (sx1 - sx0), dy + (sy1 - sy0), 1};
        };
        add(0, 0, aw, ah, 0, 0);
        if (aw < ew)            add(aw - 1, 0, aw, ah, aw, 0);              // right edge column
        if (ah < eh)            add(0, ah - 1, aw, ah, 0, ah);              // bottom edge row
        if (aw < ew && ah < eh) add(aw - 1, ah - 1, aw, ah, aw, ah);        // corner

        VkBlitImageInfo2 blit{};
        blit.sType          = VK_STRUCTURE_TYPE_BLIT_IMAGE_INFO_2;
        blit.srcImage       = hdr;
        blit.srcImageLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        blit.dstImage       = submit;
        blit.dstImageLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        blit.regionCount    = n;
        blit.pRegions       = regions;
        blit.filter         = VK_FILTER_NEAREST;
        vkCmdBlitImage2(cmd, &blit);

        // The compositor requires TRANSFER_SRC_OPTIMAL at Submit; the mirror blit
        // below reads the same layout.
        Barrier(cmd, submit, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    }
}

void Application::MirrorVrEyes(VkExtent2D active, VkExtent2D window)
{
    // Desktop mirror: each shown eye fills its slice of the window, cropped (not
    // stretched) to the slice's aspect ratio.
    {
        const int   eyes        = m_vrs->set.mirrorBoth ? 2 : 1;
        const float sliceAspect = (static_cast<float>(window.width) / static_cast<float>(eyes))
                                / static_cast<float>(std::max(window.height, 1u));
        const auto W = static_cast<int32_t>(active.width), H = static_cast<int32_t>(active.height);   // the eye's picture: the active rectangle at the top-left
        int32_t cw = W, ch = H;
        if (static_cast<float>(W) / static_cast<float>(H) > sliceAspect)
            cw = std::clamp(static_cast<int32_t>(static_cast<float>(H) * sliceAspect), 1, W);
        else
            ch = std::clamp(static_cast<int32_t>(static_cast<float>(W) / sliceAspect), 1, H);
        const VkOffset2D srcMin{(W - cw) / 2, (H - ch) / 2};
        const VkOffset2D srcMax{srcMin.x + cw, srcMin.y + ch};

        std::vector<Renderer::SwapchainBlit> blits;
        for (int eye = 0; eye < eyes; ++eye)
            blits.push_back({m_vrs->eyeSubmit[eye].GetImage(), srcMin, srcMax,
                             static_cast<float>(eye) / static_cast<float>(eyes),
                             static_cast<float>(eye + 1) / static_cast<float>(eyes)});
        m_renderer->BlitImagesToSwapchain(blits);
    }
}

void Application::SubmitVrEyes(VkExtent2D active)
{
    const auto aw = static_cast<int32_t>(active.width), ah = static_cast<int32_t>(active.height);
    const auto ew = static_cast<int32_t>(m_vrs->eyeExtent.width), eh = static_cast<int32_t>(m_vrs->eyeExtent.height);
    // The frame's commands are on the queue: hand both eyes to the compositor.
    VRSystem::VulkanHandles vk{};
    vk.instance       = m_renderer->GetInstance();
    vk.physicalDevice = m_renderer->GetPhysicalDevice();
    vk.device         = m_renderer->GetDevice();
    vk.queue          = m_renderer->GetGraphicsQueue();
    vk.queueFamily    = m_renderer->GetQueueFamily();
    const VRSystem::TextureBounds bounds{0.0f, 0.0f,
                                         static_cast<float>(aw) / static_cast<float>(ew),
                                         static_cast<float>(ah) / static_cast<float>(eh)};
    for (int eye = 0; eye < 2; ++eye)
        m_vr->Submit(eye, vk, m_vrs->eyeSubmit[eye].GetImage(),
                    m_vrs->eyeExtent.width, m_vrs->eyeExtent.height, kEyeSubmitFormat, bounds);
    SubmitVRPanel();
}

void Application::LogVrStats(VkExtent2D active)
{
    // BHR_VR_LOG=1: a line of governor stats every two seconds (headless checks).
    static const bool logStats = EnvFlag("BHR_VR_LOG");
    if (logStats && NowSeconds() - m_vrGov.statsClock > 2.0)
    {
        LOG_INFO("VR: {:.1f} fps ({:.1f} ms apart); cost {} avg {:.1f} ms (GPU {:.1f} + CPU {:.1f}), worst {:.1f} ms; "
                 "scale {:.0f}% ({}x{}), density {:.0f}%, frames below {:.0f} fps: {}",
                 m_vrGov.wallMs > 0.0f ? 1000.0f / m_vrGov.wallMs : 0.0f, m_vrGov.wallMs,
                 m_vrGov.costTimed ? "(timed)" : "(wall)", m_vrGov.frameMs, m_vrGov.gpuMs, m_vrGov.cpuMs, m_vrGov.worstMs,
                 m_vrGov.resScale * 100.0f, active.width, active.height, m_vrGov.density * 100.0f,
                 kVRMinFps, m_vrGov.framesBelowFloor);
        for (const auto& [name, ms] : m_renderer->GetTimestamps().GetAllTimesMs())
            LOG_INFO("VR:   GPU {:<14} {:.2f} ms", name, ms);
        m_vrGov.statsClock = NowSeconds();
        m_vrGov.worstMs    = 0.0f;
    }
}

void Application::CaptureVrEyes(VkExtent2D active, bool postOn)
{
    const char* names[2] = {"vr_left.exr", "vr_right.exr"};
    for (int eye = 0; eye < 2; ++eye)
    {
        const std::vector<uint16_t> px =
            m_renderer->ReadbackImageRGBA16F(postOn ? m_vrs->post[eye].GetOutputImage() : m_vrs->eyeHdr[eye].GetImage(),
                                            active.width, active.height);
        const std::vector<ExrLayer> layers = {{"", ExrLayer::Format::RGBA16F, px.data()}};
        const bool ok = !px.empty() && WriteMultiLayerExr(names[eye], active.width, active.height, layers, "");
        LOG_INFO("VR eye capture {} ({}x{}): {}", names[eye], active.width, active.height, ok ? "ok" : "FAILED");
    }
}

} // namespace bhr
