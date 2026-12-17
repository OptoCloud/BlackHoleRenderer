#pragma once

#include "Utils/Half.h"

#include <span>

namespace bhr::geo {

// Non-overlapping buffers. Float pixels are interleaved RGBA. The source
// must cover the destination, with four channels per half or cube pixel.
void PackHalfPixels(std::span<const float> rgba, std::span<Half4> dst);
void UnpackHalfPixels(std::span<const Half4> src, std::span<float> rgba);
void PackCubePixels(std::span<const float> rgba, std::span<uint32_t> dst);

} // namespace bhr::geo
