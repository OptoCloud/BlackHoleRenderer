#pragma once

// Assets/ImageWriter.h - 8-bit PNG output for the tools (PostProcessor --png, SkyPreview,
// the FlareLab / ParticleLab dumps). The one translation unit that compiles
// stb_image_write (STB_IMAGE_WRITE_IMPLEMENTATION) is ImageWriter.cpp. EXR goes through
// Assets/ExrWriter.

#include "Utils/Half.h"   // geo::Half4

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bhr {

// Tightly packed 8-bit RGB (width * height * 3 bytes). Returns false if the file
// could not be written; the caller reports it.
bool WritePngRgb8(const std::string& path, int width, int height, const uint8_t* rgb);

// The dither of the 8-bit rounding (Shaders/Post/PostDither.hlsli, the same source as the
// display pass): TPDF noise of `strength` LSB (0 = off, 1 = standard) from `seed`.
struct PngDither
{
    float    strength = 0.0f;
    uint32_t seed     = 0;
};

// The PNG writers' default: strength 1, or BHR_DITHER (0..2) when it is set.
[[nodiscard]] PngDither PngDitherFromEnv(uint32_t seed);

// Display-referred RGBA16F (already tone-mapped and encoded) -> 8-bit RGB: each of
// R, G, B clamped to [0, 1], times 255, rounded half up; alpha dropped. With a dither, the
// noise is added before the rounding (in this encoded space); `width` gives each pixel its
// (x, y) for the noise. strength 0 is bit-identical to no dither.
std::vector<uint8_t> Half4ToRgb8(const geo::Half4* pixels, size_t count, int width = 0, PngDither dither = {});

// Half4ToRgb8 + WritePngRgb8.
bool WriteHalf4Png(const std::string& path, int width, int height, const geo::Half4* pixels, PngDither dither = {});

} // namespace bhr
