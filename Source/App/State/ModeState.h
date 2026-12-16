#pragma once

// App/State/ModeState.h - which renderer draws the view: the chosen mode, the quick render
// of a resting view, full-render quality, the render lock and the distance-tier settings.
// The tier itself belongs to the body being looked at and is passed in, not kept here.

#include "App/RenderJob.h"

namespace bhr {

struct ModeState
{
    // Progressive (the realtime preview) except while render mode traces a full render.
    RenderMode  renderMode        = RenderMode::Progressive;
    RenderMode  lastEffectiveMode = RenderMode::Progressive;

    // Quick render: a full-quality trace of the current view, in place. Started with a key
    // or, opt-in, after the view has rested for a while. Unlike render mode nothing is
    // locked: moving the camera or changing a setting drops back to the realtime preview.
    bool        quickFull         = false;
    bool        idleRefine        = false;   // opt-in: quick render after idleRefineDelay s at rest
    float       idleRefineDelay   = 2.0f;
    FullQuality quickQuality      = FullQuality::Draft;
    double      lastChangeTime    = 0.0;     // last camera / scene change

    // Full-render quality (App/RenderJob.h).
    FullQuality fullQuality       = FullQuality::Final;
    FullQuality lastQuality       = FullQuality::Final;

    // Locked = nothing that would restart the full render is accepted (Application::RenderLocked).
    bool        renderLock        = false;   // user toggle (L)

    // Distance tiers (App/FarTier.h).
    bool        farCull           = true;    // use the tiers (off = always trace)
    float       farPixels         = 1.0f;    // tolerance N, pixels
};

} // namespace bhr
