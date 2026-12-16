#pragma once

// App/State/LiveView.h - what is on screen between full renders: the realtime preview
// tracer, its settle / hold bookkeeping, and the GPU post chains over the preview and over
// the full render. GPU objects (not CPU-testable); the decisions about them are elsewhere.

#include "PostProcessCore/PostProcessCore.h"
#include "PostProcessGpu/GpuPostChain.h"
#include "Progressive/SparseRenderer.h"
#include "Renderer/DisplayPass.h"

#include <cstdint>

namespace bhr {

struct LiveView
{
    SparseRenderer sparse;                        // the realtime preview tracer
    bool           previewSinglePrecision = true; // float32 preview tracer; the full render stays float64
    int            previewSteps      = 384;       // step budget of the realtime preview
    bool           previewHold       = true;      // stop tracing the preview once it has settled
    bool           previewSettled    = false;
    uint32_t       previewFullFrames = 0;         // full-density preview frames since the last change
    // The sky-only image is on the shared HDR target and nothing since has changed what it shows:
    // the full-screen sky pass (about 15 ms at 1080p) is skipped until the camera, the parameters,
    // the mode or the target size change.
    bool           skyOnlyDrawn      = false;

    GpuPostChain   livePost;                      // desktop preview post FX (PostState settings, livePostEnabled)
    bool           livePostReady     = false;
    bool           livePostValid     = false;     // the post image matches the current input and settings
    post::PostProcessSettings livePostLast{};
    GpuPostChain   fullPost;                      // the same grade over the full render's HDR (TileRenderer)
    bool           fullPostValid     = false;
    post::PostProcessSettings fullPostLast{};
    GpuPostChain*  shownPost         = nullptr;   // the chain whose image is on screen (null: none)
    DisplayPass    postPresent;                   // dither of the shown chain's image (sources: livePost, fullPost)

    // Output dither (Composite/PreviewDisplay.hlsl) of every picture on screen, in LSB of the
    // 8-bit sRGB swapchain; 0 = off. The seed advances only on frames that changed the
    // picture, so a held preview or a finished render does not crawl.
    float          ditherStrength    = 1.0f;
    uint32_t       ditherFrame       = 0;
};

} // namespace bhr
