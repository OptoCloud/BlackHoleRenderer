#pragma once

// PostProcessCore/PostKernels.h - the C++ entry to the per-pixel post-process math.
//
// The math lives ONCE in Shaders/Post/PostShared.hlsli (one header per effect), written in
// the common subset of C++ and HLSL (Shaders/Post/PostCompat.hlsli). This header includes
// it inside namespace bhr::post, so the CPU backend (CpuPostProcessBackend: PostProcessor
// CLI, FlareLab, tests) and the GPU post chain (PostProcessGpu/GpuPostChain: live preview,
// VR, the app's exported frames, PostProcessor --gpu) run the same source. The shared
// functions take PostParams (MakePostParams, PostFrameBuilders.h) instead of the settings,
// so the same bytes can be uploaded to the GPU. Include it only where pixels are run.
//
// PRECISION NOTE: the post-process math is float throughout; the working buffers are RGBA16F
// (Half4 here, rgba16f images on the GPU), so both paths round at the same places.

#include "PostProcessCore/PostSettings.h"
#include "Utils/Color.h"

#include <cstring>

namespace bhr::post {

// The shared per-pixel effects.
#include "Post/PostShared.hlsli"

// Half <-> float: Utils/Half.h (geo::FloatToHalfBits, geo::HalfBitsToFloat).
using geo::HalfBitsToFloat;

inline Vec4 LoadHalf4(const Half4* buf, int x, int y, int w) { return ImgLoad(buf, x, y, w); }

inline Vec4 LoadHalf4Clamped(const Half4* buf, int x, int y, int w, int h)
{
    return ImgLoadClamped(buf, x, y, w, h);
}

inline void StoreHalf4(Half4* buf, int x, int y, int w, const Vec3& rgb, float a)
{
    buf[static_cast<size_t>(y) * w + x] = geo::ToHalf4(rgb, a);
}

inline Vec3     ApplyTonemap(const Vec3& hdr, TonemapOperator op) { return ApplyTonemap(hdr, static_cast<uint>(op)); }
inline Vec3     ApplyTonemap(const Vec3& hdr, TonemapOperator op, float headroom)
{
    return ApplyTonemap(hdr, static_cast<uint>(op), headroom);
}

} // namespace bhr::post
