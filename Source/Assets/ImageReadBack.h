#pragma once

// Assets/ImageReadBack.h - decodes the pictures Assets/ImageWrite.h writes, with each
// format's own library (libpng, libtiff, libjxl, libavif), into samples plus the colour
// tags found in the file. For the round-trip tests and for tools that check an export.

#include "Assets/ColorSpace.h"
#include "Assets/ImageWrite.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace bhr::image {

struct DecodedPicture
{
    int                width   = 0;
    int                height  = 0;
    int                bits    = 0;     // per sample
    bool               isFloat = false;
    std::vector<float> samples;         // interleaved RGB, rows top to bottom; integer codes as exact floats

    std::optional<ColorSpace> tagged;   // from cICP (PNG), nclx (AVIF) or the JXL colour encoding
    std::optional<std::array<uint8_t, 4>> cicp; // primaries, transfer, matrix, full range (PNG, AVIF)
    bool                 srgbChunk = false;     // PNG sRGB chunk
    std::vector<uint8_t> icc;                   // PNG iCCP or TIFF ICC profile
    bool                 hasMdcv = false;       // PNG mastering display
    std::optional<std::array<double, 2>> contentLight; // MaxCLL, MaxFALL in nits (PNG cLLI, AVIF clli)
    float                intensityTarget = 0.0f; // JPEG XL
};

// Returns an empty string on success, else the reason.
[[nodiscard]] std::string DecodePicture(std::span<const uint8_t> bytes, PictureFormat format, DecodedPicture& out);

} // namespace bhr::image
