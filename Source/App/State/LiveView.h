#pragma once

// App/State/LiveView.h - what is on screen between full renders: the realtime preview
// tracer, its settle / hold bookkeeping, the far tier's flat sky pass, and the GPU post
// chains over the preview and over the full render. GPU objects (not CPU-testable); the
// decisions about them are elsewhere.

#include "App/State/DisplaySettings.h"
#include "App/State/PreviewHold.h"
#include "App/State/PreviewSettings.h"
#include "FlatSpace/SkyTracePass.h"
#include "PostProcessCore/PostSettings.h"
#include "PostProcessGpu/GpuPostChain.h"
#include "Progressive/SparseRenderer.h"
#include "Renderer/DisplayPass.h"

#include <cstdint>

namespace bhr {

struct LiveView
{
    SparseRenderer sparse;                        // the realtime preview tracer
    bool           previewSinglePrecision = true; // float32 preview tracer; the full render stays float64
    PreviewSettings set;                          // step budget, hold, output dither (the GUI's knobs)
    bool           previewSettled    = false;
    PreviewHoldState hold;                        // full-density frames since the last change (App/State/PreviewHold.h)
    // The sky-only image is on the shared HDR target and nothing since has changed what it shows:
    // the full-screen sky pass (about 15 ms at 1080p) is skipped until the camera, the parameters,
    // the mode or the target size change.
    bool           skyOnlyDrawn      = false;
    bool           tracerUnloaded    = false;     // unloaded far tier: the per-pixel targets are 1x1 (freed)
    SkyTracePass   skyPass;                       // the sky-only pass (far tier), with its point lens and light

    GpuPostChain   livePost;                      // desktop preview post FX (PostState settings, livePostEnabled)
    bool           livePostReady     = false;
    bool           livePostValid     = false;     // the post image matches the current input and settings
    post::PostProcessSettings livePostLast{};
    GpuPostChain   fullPost;                      // the same grade over the full render's HDR (TileRenderer)
    bool           fullPostValid     = false;
    post::PostProcessSettings fullPostLast{};
    GpuPostChain*  shownPost         = nullptr;   // the chain whose image is on screen (null: none)
    DisplayPass    postPresent;                   // dither of the shown chain's image (sources: livePost, fullPost)

    // The output dither's seed (PreviewSettings::ditherStrength): it advances only on frames
    // that changed the picture, so a held preview or a finished render does not crawl.
    uint32_t       ditherFrame       = 0;

    // The desktop window's output mode decision (App/Frame/DisplayOutput).
    DisplayOutputState output;
};

} // namespace bhr
