#pragma once

// App/State/PreviewSettings.h - the realtime preview's knobs (Renderer page, settings file):
// plain values the GUI edits without the preview tracer (App/State/LiveView.h).

#include "App/State/DisplaySettings.h"
#include "App/State/ExportSettings.h"

namespace bhr {

struct PreviewSettings
{
    int   previewSteps   = 384;    // step budget of the realtime preview
    bool  previewHold    = true;   // stop tracing the preview once it has settled
    // Output dither (Composite/PreviewDisplay.hlsl) of every picture on screen, in LSB of an
    // 8-bit output; 0 = off. When it runs: display.dither (auto = on 8-bit outputs only).
    float ditherStrength = 1.0f;
    // The desktop window's output mode, paper white and peak (App/State/DisplaySettings.h).
    DisplaySettings display;
    // The display picture F12 and render mode's "Save picture" write (App/State/ExportSettings.h).
    PictureExportSettings picture;
};

} // namespace bhr
