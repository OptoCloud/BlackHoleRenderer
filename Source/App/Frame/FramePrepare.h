#pragma once

// App/Frame/FramePrepare.h - the frame's steps between posing the camera and recording the
// trace: the starfield's observer, a change of render mode, and the trace preparation (edits,
// quality, budgets, the parameter upload). Each takes a context of references to only what it
// uses, built on the stack by the application (App/Frame.cpp); no allocation, no virtual call.

#include "App/State/RenderJob.h"
#include "App/State/EditWatch.h"
#include "BlackHole/BlackHoleParams.h"

namespace bhr {

class  Renderer;
class  TileRenderer;
class  SparseRenderer;
class  TracedBodyGpu;
class  NearStarStream;
struct FrameView;
struct JobRunner;
struct LiveView;
struct ModeState;
struct Scene;

// The starfield follows the camera: the nav's tiered position, the observer the procedural
// starfield is seen from, and the generated stars around the camera (nearStarsOn).
void UpdateUniverseNav(Scene& scene, BlackHoleParams& body, NearStarStream& nearStars, bool nearStarsOn);

// The effective mode changed: the preview's history is dropped, and the full render starts
// under the picture that was on screen. Camera movement restarts the full render.
struct ModeChangeCtx
{
    ModeState&    mode;
    LiveView&     live;
    TileRenderer& tile;
    Renderer&     renderer;       // the storage image a new full render is seeded from
};
void ApplyModeChange(const ModeChangeCtx& c, const FrameView& view);

// Edits of the traced body restart the trace; the quality, the budget and the composite
// suppression follow the mode and the job; the parameters are uploaded. True when the body
// changed since the last frame.
struct PrepareCtx
{
    EditWatch<GpuBlackHole>& bhEdits;
    ModeState&               mode;
    SparseRenderer&          preview;
    TileRenderer&            tile;
    const JobRunner&         jobs;
    TracedBodyGpu&           bodyGpu;
    Renderer&                renderer;   // this frame's command buffer
};
[[nodiscard]] bool PrepareTrace(const PrepareCtx& c, const BlackHoleParams& body, RenderMode effective);

} // namespace bhr
