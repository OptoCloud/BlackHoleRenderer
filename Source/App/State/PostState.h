#pragma once

// App/State/PostState.h - the post-process grade: the settings, the drivers they are
// resolved against each frame, and the CPU grade of a converged frame.

#include "PostProcessBackend/CpuPostProcessBackend.h"
#include "PostProcessCore/PostEffects.h"
#include "PostProcessCore/PostSettings.h"

#include <cstdint>
#include <span>

namespace bhr {

struct BlackHoleParams;
class Timeline;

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

// The timeline's drivers, one sample per frame at the timeline's fps (the frames a sequence
// job renders), mapped exactly as PostProcessor maps the rendered EXRs' telemetry, into
// s.track. Rebuilt only when the keys or the mapping change. `params`: the parameters the
// timeline is evaluated against (those of the body the timeline was recorded around).
void EnsurePostTrack(PostState& s, const Timeline& tl, const BlackHoleParams& params);

// This frame's grade: s.settings resolved against the drivers, into s.resolved. fromTimeline:
// the timeline's telemetry is under the camera (and not overridden), so the drivers are the
// track's frame at sampleTime with its history; else the manual drivers alone at frameNo.
// Sets s.dirty (the CPU grade follows the drivers too) and returns true when the resolved
// settings changed, the per-frame frameIndex aside.
bool ResolvePost(PostState& s, bool fromTimeline, double sampleTime, uint32_t frameNo);

// The CPU grade of a converged frame read back as linear RGBA16F (4 halves per pixel) into
// s.cpu at frameIndex; clears s.dirty. False when the readback is not a whole frame of
// s.cpu's size (empty: the readback failed): nothing is graded and s.dirty stays set, so the
// next frame tries again.
[[nodiscard]] bool GradeReadback(PostState& s, std::span<const uint16_t> linear, uint32_t frameIndex);

} // namespace bhr
