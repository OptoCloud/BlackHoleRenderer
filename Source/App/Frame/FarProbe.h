#pragma once

// App/Frame/FarProbe.h - the sky-only tier's point of light. Far enough out the hole, its disk
// and the objects around it are one unresolved source: its flux is measured by tracing a small
// probe image of the hole region (32x32) and scaled by 1/d^2 between probes. Also the unloaded
// tier, which frees the preview tracer's per-pixel targets.

#include "App/State/RenderJob.h"
#include "BlackHole/BlackHoleParams.h"
#include "Progressive/SparseRenderer.h"
#include "Renderer/Image.h"
#include "Utils/Math.h"

namespace bhr {

class  Camera;
class  Renderer;
struct LiveView;
struct TracerDeps;

struct FarProbe
{
    SparseRenderer tracer;              // 32x32 preview tracer, built on the first probe
    Image          hdr;
    bool           ready     = false;
    DVec3          flux{0.0};           // flux measured at fluxDist (radiance x sr)
    double         fluxDist  = 0.0;
    DVec3          fluxDir{0.0};        // hole -> camera direction at the probe
    GpuBlackHole   fluxBh{};            // the parameters it was measured with
    double         fluxTime  = -1e9;
};

// Frees the probe's tracer and image (rebuilt on the next probe).
void ReleaseFarProbe(FarProbe& probe, Renderer& renderer);

// The sky-only frame's lens: the hole as a point lens beside the stars, and in the preview
// (requested Progressive) its unresolved light as one point, re-measured only when the
// parameters or the viewing angle moved (at most 4 times a second, `now` in seconds).
struct SkyLensCtx
{
    const TracerDeps& deps;             // the probe is built over them
    FarProbe&         probe;
    LiveView&         live;             // preview step budget and precision; its sky pass takes the lens
};
void UpdateSkyLens(const SkyLensCtx& c, const BlackHoleParams& body, const Camera& camera, RenderMode requested,
                   uint32_t heightPx, double now);

// Unloaded tier: the preview tracer's targets shrink to 1x1 (and the probe goes), or come back.
void SetTracerUnloaded(const TracerDeps& deps, LiveView& live, FarProbe& probe, bool unloaded);

} // namespace bhr
