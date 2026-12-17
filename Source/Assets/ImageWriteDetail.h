#pragma once

// Assets/ImageWriteDetail.h - internals shared by the ImageWrite*.cpp encoders (not for
// callers): the picture after colour conversion and quantisation, and one encoder per format.

#include "Assets/ImageWrite.h"

#include <cstdint>
#include <string>
#include <vector>

namespace bhr::image::detail {

// Interleaved RGB samples in the target colour space: integer codes (u16, full range of
// `bits`) or float signal values (f32), plus the content light levels for HDR tags.
struct EncodedImage
{
    int                   width  = 0;
    int                   height = 0;
    int                   bits   = 16;    // integer sample depth (16, or 10 / 12 for AVIF)
    bool                  isFloat = false;
    std::vector<uint16_t> u16;
    std::vector<float>    f32;
    double                maxCllNits  = 0.0; // brightest component of any pixel
    double                maxFallNits = 0.0; // frame average of each pixel's brightest component
};

// Colour conversion and quantisation (round half up, clamped to the code range).
[[nodiscard]] EncodedImage Encode(const LinearImageView& image, const PictureOptions& options, int bits, bool asFloat);

[[nodiscard]] std::string EncodePng(const EncodedImage& img, const PictureOptions& options, std::vector<uint8_t>& out);
[[nodiscard]] std::string EncodeTiff(const EncodedImage& img, const PictureOptions& options, std::vector<uint8_t>& out);
[[nodiscard]] std::string EncodeJxl(const EncodedImage& img, const PictureOptions& options, std::vector<uint8_t>& out);
[[nodiscard]] std::string EncodeAvif(const EncodedImage& img, const PictureOptions& options, std::vector<uint8_t>& out);

} // namespace bhr::image::detail
