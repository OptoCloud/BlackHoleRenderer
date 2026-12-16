#pragma once

// App/State/PreviewSettings.h - the realtime preview's knobs (Renderer page, settings file):
// plain values the GUI edits without the preview tracer (App/State/LiveView.h).

namespace bhr {

struct PreviewSettings
{
    int   previewSteps   = 384;    // step budget of the realtime preview
    bool  previewHold    = true;   // stop tracing the preview once it has settled
    // Output dither (Composite/PreviewDisplay.hlsl) of every picture on screen, in LSB of the
    // 8-bit sRGB swapchain; 0 = off.
    float ditherStrength = 1.0f;
};

} // namespace bhr
