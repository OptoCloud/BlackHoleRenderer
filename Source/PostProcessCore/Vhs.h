#pragma once

// PostProcessCore/Vhs.h - host side of the VHS record/playback chain. The chain
// itself (every stage, CPU and GPU) is Shaders/Post/PostVhs.hlsli.
//
// BuildVhsFrame turns the settings into the per-frame block the stages read: the format's
// timing and levels, the analog filters as biquads (bilinear transform of the circuits'
// corners), the head response tables (gap loss x Wallace spacing loss, gap loss x azimuth
// loss) as zero-phase FIRs, the servo and noise magnitudes scaled by the wear, and the
// work buffer layout. RunVhsCpu is the CPU reference: the same stage functions on the
// thread pool, in the order the GPU chain dispatches them.

#include "PostProcessCore/PostSettings.h"

namespace bhr::post {
#include "Post/PostVhsFrame.hlsli"   // VhsFrame, the stage ids
} // namespace bhr::post

#include <cstddef>
#include <vector>

namespace bhr::post {

VhsFrame BuildVhsFrame(const PostProcessSettings& s, int w, int h);

// Floats in the work buffer (planes + per-row arrays).
size_t VhsWorkFloats(const VhsFrame& f);

// Threads of one stage (VhsStageThreads), and the stage run on the CPU thread pool. `in` is
// read by the source stage, `out` written by the display stage (w x h each).
void RunVhsStageCpu(const VhsFrame& f, uint32_t stage, uint32_t gen, const Half4* in, Half4* out, float* work);

// The whole chain: in (display image) -> out. `work` is resized as needed and may be reused.
void RunVhsCpu(const VhsFrame& f, const Half4* in, Half4* out, std::vector<float>& work);

} // namespace bhr::post
