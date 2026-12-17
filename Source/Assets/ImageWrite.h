#pragma once

// Assets/ImageWrite.h - display-referred picture export: PNG (16-bit), TIFF (16-bit or
// 32-bit float), JPEG XL (16-bit or 32-bit float, lossless by default) and AVIF (10/12-bit,
// only when built with BHR_EXPORT_AVIF). Input is a linear Rec.709 picture, 1.0 = paper white
// (the output of the tone map / grade; values above 1 are HDR highlights), converted on the
// CPU to the chosen colour space (Assets/ColorSpace.h) and tagged in the file:
//
//   PNG   cICP always; sRGB chunk (sRGB) or an ICC profile (other SDR and linear spaces);
//         mDCV + cLLI for PQ and HLG
//   TIFF  ICC profile (no PQ / HLG: TIFF has no tag for them)
//   JXL   its own colour encoding (primaries, white point, transfer), intensity target
//   AVIF  nclx (H.273 code points) and clli for PQ / HLG
//
// The scene-linear master is an EXR (Assets/ExrWriter.h); nothing here writes EXR. Files
// are written atomically (a temporary next to the target, then renamed over it).

#include "Assets/ColorSpace.h"
#include "Utils/Half.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bhr::image {

enum class PictureFormat : uint8_t { Png, Tiff, Jxl, Avif };

struct PictureFormatInfo
{
    PictureFormat    id;
    std::string_view key;       // settings / CLI name
    std::string_view label;     // UI name
    std::string_view extension; // with the dot
};

[[nodiscard]] std::span<const PictureFormatInfo> AllPictureFormats();
[[nodiscard]] const PictureFormatInfo& Info(PictureFormat f);
[[nodiscard]] std::optional<PictureFormat> ParsePictureFormat(std::string_view key);
// From a file name's extension (.png, .tif, .tiff, .jxl, .avif; case-insensitive).
[[nodiscard]] std::optional<PictureFormat> PictureFormatFromPath(const std::filesystem::path& path);
// The picture beside an EXR: the same folder and stem, the format's extension
// ("shots/a_view.exr" -> "shots/a_view.png"). A path not ending in ".exr" gets the extension added.
[[nodiscard]] std::string PicturePathBeside(const std::string& exrPath, PictureFormat f);
// Whether this build can write the format (AVIF needs BHR_EXPORT_AVIF).
[[nodiscard]] bool IsAvailable(PictureFormat f);
// Empty when the format can carry the colour space with a real tag, else the reason.
[[nodiscard]] std::string_view Unsupported(PictureFormat f, ColorSpace c);

struct PictureOptions
{
    PictureFormat format = PictureFormat::Png;
    ColorSpace    color  = ColorSpace::Srgb;
    EncodeParams  levels;  // paper white / peak nits (PQ, HLG, scRGB, the linear JXL intensity)
    // TIFF / JPEG XL: 32-bit float samples instead of 16-bit integers. Only for the linear
    // spaces (unclamped, keeps HDR and out-of-gamut values); scRGB is always float.
    bool          floatSamples = false;
    // JPEG XL: 0 = lossless (default), else the Butteraugli distance (1 = visually lossless).
    float         jxlDistance = 0.0f;
    int           jxlEffort   = 7;  // 1 (fast) .. 9
    // AVIF: 10 or 12 bits; quality 100 = lossless (identity matrix, 4:4:4), else 0..99.
    int           avifDepth   = 12;
    int           avifQuality = 90;
    int           avifSpeed   = 6;  // 0 (slow) .. 10
};

// A linear Rec.709 picture, rows top to bottom, `channels` floats per pixel (3 or 4; a
// fourth channel is ignored).
struct LinearImageView
{
    int                     width    = 0;
    int                     height   = 0;
    int                     channels = 4;
    std::span<const float>  pixels;
};

// The encoded file in memory. Returns an empty string on success, else the reason.
[[nodiscard]] std::string EncodePicture(const LinearImageView& image, const PictureOptions& options,
                                        std::vector<uint8_t>& out);

// EncodePicture + an atomic write to `path`. Returns an empty string on success, else a
// message that names the path.
[[nodiscard]] std::string WritePicture(const std::filesystem::path& path, const LinearImageView& image,
                                       const PictureOptions& options);

// RGBA16F readbacks (what the app's images hold) to the float input.
[[nodiscard]] std::vector<float> HalfToFloat(std::span<const geo::Half4> pixels);

// Write `bytes` to `path` through `<path>.tmp` and a rename. "" or the error.
[[nodiscard]] std::string WriteFileAtomic(const std::filesystem::path& path, std::span<const uint8_t> bytes);

} // namespace bhr::image
