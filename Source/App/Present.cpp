// The frame's picture into the swapchain: every path goes through a display pass
// (Renderer/DisplayPass, Composite/PreviewDisplay.hlsl), whose output dither replaces the
// undithered 8-bit rounding of the blit into the sRGB swapchain. The images the passes read
// (the storage image, the post chains' outputs) stay undithered for the EXR captures.

#include "Frame/FramePresent.h"
#include "App/State/LiveView.h"
#include "App/State/PreviewSettings.h"
#include "BlackHole/TileRenderer.h"
#include "Renderer/Renderer.h"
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

float DitherStrength(const PreviewSettings& s)
{
    return EnvDither().value_or(s.ditherStrength);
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
                         .ditherStrength = DitherStrength(live.set),
                         .ditherSeed     = live.ditherFrame};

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


} // namespace bhr
