#pragma once

// App/State/PostState.h - the post-process grade: the settings, the drivers they are
// resolved against each frame, and the CPU grade of a converged frame.

#include "PostProcessBackend/CpuPostProcessBackend.h"
#include "PostProcessCore/PostEffects.h"
#include "PostProcessCore/PostProcessCore.h"

#include <cstdint>

namespace bhr {

struct PostState
{
    // THE post settings: live preview, VR and the graded final frame all read this one struct.
    post::PostProcessSettings   settings;
    // Effect system: settings resolved against this frame's drivers. Every grade (live
    // preview, VR, full live view, CPU post) uses resolved. Drivers: the timeline telemetry
    // under the camera (history replayed from the timeline's first frame, the same track
    // PostProcessor builds from the rendered EXRs), else the manual values.
    post::PostProcessSettings   resolved;
    post::PostFrameInput        frameIn{};
    post::PostDriverSample      manualDrivers{};
    bool                        manualOverride = false;
    post::PostDriverTrack       track;
    uint64_t                    trackKey = 0;

    // CPU post-process. Default off: the live view uses the GPU bloom + tonemap composite.
    // When on, the converged Normal-view frame is graded with the shared PostProcessCore
    // (readback hdrColor -> grade -> upload to the display image). Re-grades only when
    // dirty (settings change or a fresh convergence), not per frame.
    post::CpuPostProcessBackend cpu;
    bool                        cpuEnabled = false;
    bool                        dirty      = true;

    // GPU post FX on the live view (desktop preview and VR; BHR_VR_POST).
    bool                        livePostEnabled = false;
};

} // namespace bhr
