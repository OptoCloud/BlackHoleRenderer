#pragma once

// App/State/PreviewHold.h - when the realtime preview may stop tracing. The preview reaches one
// ray per pixel and then repeats itself, so once two full-density frames are on screen and
// nothing changed the trace and the live post pass rest and the last picture is shown.
// Pure decision logic (no GPU, no allocation), tested in Tests/TestChangeWatch.cpp.

#include <cstdint>

namespace bhr {

struct PreviewHoldState
{
    uint32_t fullFrames = 0;       // full-density frames traced since the last change
    uint32_t steps      = 0;       // the preview step budget the picture was traced with
    bool     farCamera  = false;   // the tracer variant (float32 or far float64) it was traced with
    bool     haveKey    = false;
};

struct PreviewHoldIn
{
    bool     cameraMoved   = false;
    bool     paramsChanged = false;
    bool     needsReset    = false;   // SparseRenderer::NeedsReset (resize, invalidate, mode flip)
    bool     hold          = true;    // the setting
    bool     paused        = false;
    uint32_t steps         = 0;       // preview step budget this frame
    bool     farCamera     = false;
};

constexpr uint32_t kPreviewHoldFrames = 2;

// True when a trace input that has no change flag of its own (step budget, tracer variant)
// differs from the one the picture was made with; the caller then restarts the tracer.
[[nodiscard]] constexpr bool PreviewKeyChanged(PreviewHoldState& s, const PreviewHoldIn& in)
{
    const bool changed = !s.haveKey || s.steps != in.steps || s.farCamera != in.farCamera;
    s.haveKey   = true;
    s.steps     = in.steps;
    s.farCamera = in.farCamera;
    if (changed)
        s.fullFrames = 0;
    return changed;
}

// True when this frame can show the held picture. Call after PreviewKeyChanged (and the
// restart it asks for), so needsReset already reflects it.
[[nodiscard]] constexpr bool PreviewSettled(PreviewHoldState& s, const PreviewHoldIn& in)
{
    const bool changed = in.cameraMoved || in.paramsChanged || in.needsReset || !(in.hold || in.paused);
    if (changed)
        s.fullFrames = 0;
    return !changed && s.fullFrames >= kPreviewHoldFrames;
}

// After a traced frame: counts it when the preview is at full density with the camera still.
constexpr void PreviewTraced(PreviewHoldState& s, bool cameraMoved, float density)
{
    s.fullFrames = (!cameraMoved && density >= 1.0f) ? s.fullFrames + 1 : 0;
}

} // namespace bhr
