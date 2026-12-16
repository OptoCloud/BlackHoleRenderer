#pragma once

// App/State/ModeState.h - which renderer draws the view: the chosen mode, the quick render
// of a resting view, full-render quality, the render lock and the distance-tier settings.
// The tier itself belongs to the body being looked at and is passed in, not kept here.

#include "App/State/RenderJob.h"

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

    // Full-render quality (App/State/RenderJob.h).
    FullQuality fullQuality       = FullQuality::Final;
    FullQuality lastQuality       = FullQuality::Final;

    // Locked = nothing that would restart the full render is accepted (Application::RenderLocked).
    bool        renderLock        = false;   // user toggle (L)

    // Distance tiers (App/FarTier.h).
    bool        farCull           = true;    // use the tiers (off = always trace)
    float       farPixels         = 1.0f;    // tolerance N, pixels
};

// What the mode choice depends on outside ModeState, gathered by the caller each frame.
struct ModeInputs
{
    bool   vrActive  = false;   // a headset frame: always the realtime preview
    bool   inStudio  = false;   // render mode (R) sets renderMode itself
    bool   jobActive = false;   // a render job traces whatever the distance
    int    farTier   = 0;       // distance tier of the body in view (App/FarTier.h)
    double now       = 0.0;     // seconds, the same clock as lastChangeTime
};

// The renderer that draws this frame: renderMode unless it is the realtime preview, which
// gives way to the sky-only pass when the body in view is too far to matter (farCull), and
// to a full render of a resting view (quickFull, or idleRefine once the view has rested
// idleRefineDelay seconds). Neither in VR nor in render mode.
[[nodiscard]] RenderMode EffectiveMode(const ModeState& m, const ModeInputs& in);

// Unloaded tier: the preview tracer's targets are freed when the frame draws the sky alone
// because the body is past the unload distance (or out of view), not because the user chose
// the sky-only mode.
[[nodiscard]] constexpr bool WantTracerUnloaded(RenderMode effective, RenderMode requested, int farTier)
{
    return effective == RenderMode::SkyOnly && requested == RenderMode::Progressive && farTier >= 2;
}

// Quality of the full render: the quick-render quality for a quick render or idle refine of
// the live view, the full-render quality for render mode and jobs.
[[nodiscard]] FullQuality EffectiveQuality(const ModeState& m, bool jobActive);

} // namespace bhr
