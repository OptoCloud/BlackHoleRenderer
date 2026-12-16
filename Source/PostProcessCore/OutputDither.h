#pragma once

// PostProcessCore/OutputDither.h - the C++ entry to the output dither of
// Shaders/Post/PostDither.hlsli (TPDF noise in the encoded space before the rounding to
// integer codes). The same source runs in the GPU display pass (Composite/PreviewDisplay.hlsl);
// on the CPU it dithers the 8-bit PNGs of Assets/ImageWriter.
//
// BHR_DITHER=<strength> (0..2; 0 = off) overrides the strength everywhere, for
// reproducible tests and comparisons.

#include "Utils/Env.h"
#include "Utils/Half.h"
#include "Utils/Math.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>

namespace bhr::post {

#include "Post/PostCompat.hlsli"
#include "Post/PostDither.hlsli"

// The dither of one output: strength in LSB (0 = off, 1 = the standard TPDF dither) and
// the seed of this frame's noise.
struct OutputDither
{
    float    strength = 0.0f;
    uint32_t seed     = 0;
};

inline constexpr float kDitherStrengthMax = 2.0f;

// BHR_DITHER, when it is set to a number (clamped to 0..2).
[[nodiscard]] inline std::optional<float> EnvDitherStrength()
{
    double v = 0.0;
    if (!EnvNumber("BHR_DITHER", v, 0.0, kDitherStrengthMax))
        return std::nullopt;
    return static_cast<float>(v);
}

} // namespace bhr::post
