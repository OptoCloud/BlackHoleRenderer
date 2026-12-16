// The frame's picture into the swapchain: every path goes through a display pass
// (Renderer/DisplayPass, Composite/PreviewDisplay.hlsl), whose output dither replaces the
// undithered 8-bit rounding of the blit into the sRGB swapchain. The images the passes read
// (the storage image, the post chains' outputs) stay undithered for the EXR captures.

#include "App/Frame/FramePresent.h"
#include "App/State/LiveView.h"
#include "App/State/PreviewSettings.h"
#include "Trace/TileRenderer.h"
#include "App/FrameView.h"
#include "App/State/PostState.h"
#include "Renderer/Renderer.h"

#include <cstring>
#include "PostProcessCore/OutputDither.h"

#include <cstdint>
#include <optional>

namespace bhr {

namespace {

// BHR_DITHER, read once: it wins over the setting for the whole run.
const std::optional<float>& EnvDither()
{
    static const std::optional<float> env = post::EnvDitherStrength();
    return env;
}

} // namespace

float DitherStrength(const PreviewSettings& s, bool eightBitOutput)
{
    return EffectiveDither(EnvDither().value_or(s.ditherStrength), s.display.dither, eightBitOutput);
}

void PresentView(const PresentCtx& c, RenderMode effective, bool pictureChanged)
{
    LiveView& live = c.live;
    // A new noise pattern only with a new picture: a held preview or a finished render keeps
    // its grain still instead of crawling.
    if (pictureChanged)
        ++live.ditherFrame;
    DisplayParams params{.transform      = DisplayTransform::ExposureReinhard,
                         .exposureEV     = c.tile.GetExposureEV(),
                         .ditherStrength = DitherStrength(live.set, c.renderer.GetOutputMode() == OutputMode::Sdr8),
                         .ditherSeed     = live.ditherFrame,
                         .headroom       = live.output.headroom};

    // A graded view lives in its post chain's own image (display-referred already).
    if (const GpuPostChain* post = live.shownPost; post != nullptr && live.postPresent.Ready())
    {
        params.transform = DisplayTransform::Passthrough;
        const VkExtent2D ext = c.renderer.GetRenderExtent();
        live.postPresent.Record(c.renderer.GetCurrentCmd(), ext, params, post == &live.fullPost ? 1 : 0);
        c.renderer.BlitImagesToSwapchain({{live.postPresent.GetImage(), {0, 0},
                                           {static_cast<int32_t>(ext.width), static_cast<int32_t>(ext.height)}, 0.0f, 1.0f}});
        return;
    }
    // Full: the composite (or a CPU grade) is tone mapped already. Preview and sky-only
    // frames are linear HDR: the full render's exposure and Reinhard curve (no bloom), out
    // of place, so the held image stays linear.
    if (effective == RenderMode::Full)
        params.transform = DisplayTransform::Passthrough;
    c.renderer.PresentStorageImage(params);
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
        post.cpu.Grade(post.resolved);
        c.renderer.UploadStorageImageRGBA16F(
            reinterpret_cast<const uint16_t*>(post.cpu.OutputBuffer()), w, h);
        post.dirty = false;
    }
}

} // namespace bhr
