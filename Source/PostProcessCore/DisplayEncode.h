#pragma once

// PostProcessCore/DisplayEncode.h - the C++ entry to Shaders/Post/PostDisplayEncode.hlsli:
// PQ (SMPTE ST 2084), scRGB, BT.709 -> BT.2020 and the highlight curve to a display's peak,
// the same source the swapchain encode pass (Composite/OutputEncode.hlsl) runs. Used by the
// tests and by the host side of the encode pass (paper white, headroom).

#include "PostProcessCore/OutputDither.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace bhr::post {

#include "Post/PostDisplayEncode.hlsli"

// 10-bit full-range code of an encoded value in [0, 1] (what a UNORM store rounds to).
[[nodiscard]] inline uint32_t Code10(float e)
{
    return static_cast<uint32_t>(std::floor(std::clamp(e, 0.0f, 1.0f) * 1023.0f + 0.5f));
}

// Headroom h = peak / paper white, at least 1 (a paper white above the peak clips to SDR).
[[nodiscard]] inline float DisplayHeadroom(float peakNits, float paperWhiteNits)
{
    if (!(peakNits > 0.0f) || !(paperWhiteNits > 0.0f))
        return 1.0f;
    return std::max(1.0f, peakNits / paperWhiteNits);
}

} // namespace bhr::post
