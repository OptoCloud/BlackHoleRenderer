#pragma once

// Assets/ColorSpace.h - colour spaces of the display-referred picture exports (PNG, TIFF,
// JPEG XL, AVIF; Assets/ImageWrite.h): primaries, RGB <-> XYZ matrices derived from the
// chromaticities, the transfer functions (sRGB, ST 2084 PQ, BT.2100 HLG with its OOTF) and
// a per-pixel encoder from the renderer's working space. All in double on the CPU.
//
// Input convention of every encoder: linear Rec.709 / sRGB primaries, D65, display-referred,
// 1.0 = paper white (what the tone map hands to an SDR display; values above 1 are HDR
// highlights up to peak / paper white). The renderer's working space is linear Rec.709, so
// wide-gamut exports re-express the same colours, they add none.

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace bhr::image {

enum class ColorSpace : uint8_t
{
    Srgb,          // Rec.709 primaries, sRGB piecewise curve (IEC 61966-2-1)
    DisplayP3,     // P3-D65 primaries, sRGB curve
    LinearRec709,  // Rec.709 primaries, linear, 1.0 = paper white
    LinearRec2020, // Rec.2020 primaries, linear, 1.0 = paper white
    Rec2020Pq,     // Rec.2020 primaries, SMPTE ST 2084 (HDR10), absolute nits
    Rec2020Hlg,    // Rec.2020 primaries, BT.2100 HLG on a display of the given peak
    ScRgb,         // Rec.709 primaries, linear, 1.0 = 80 nits (Windows scRGB), float only
};

enum class Primaries : uint8_t { Rec709, DisplayP3, Rec2020 };
enum class Transfer : uint8_t { Srgb, Linear, Pq, Hlg };

struct ColorSpaceInfo
{
    ColorSpace       id;
    std::string_view key;    // settings / CLI name, e.g. "rec2020-pq"
    std::string_view label;  // UI name
    Primaries        primaries;
    Transfer         transfer;
    bool             hdr;          // needs paper white / peak (PQ, HLG, scRGB)
    bool             floatOnly;    // only float samples carry it (scRGB)
    uint8_t          cicpPrimaries; // ITU-T H.273 ColourPrimaries
    uint8_t          cicpTransfer;  // ITU-T H.273 TransferCharacteristics
};

[[nodiscard]] std::span<const ColorSpaceInfo> AllColorSpaces();
[[nodiscard]] const ColorSpaceInfo& Info(ColorSpace c);
[[nodiscard]] std::optional<ColorSpace> ParseColorSpace(std::string_view key);
// H.273 code points back to a colour space (1/8 gives LinearRec709: scRGB shares them).
[[nodiscard]] std::optional<ColorSpace> ColorSpaceFromCicp(uint8_t primaries, uint8_t transfer);

using Vec3 = std::array<double, 3>;
using Mat3 = std::array<Vec3, 3>; // row major: out[i] = sum_j m[i][j] in[j]

struct Chromaticity { double x = 0.0, y = 0.0; };
struct PrimariesXy { Chromaticity r, g, b, white; };

[[nodiscard]] const PrimariesXy& PrimariesOf(Primaries p);
[[nodiscard]] Vec3 WhiteXyz(Chromaticity white); // Y = 1
[[nodiscard]] Mat3 RgbToXyz(const PrimariesXy& p);
[[nodiscard]] Mat3 Inverse(const Mat3& m);
[[nodiscard]] Mat3 Multiply(const Mat3& a, const Mat3& b);
[[nodiscard]] Vec3 Apply(const Mat3& m, const Vec3& v);
// Linear RGB in `from` primaries -> linear RGB in `to` primaries (same white: all are D65).
[[nodiscard]] Mat3 ConversionMatrix(Primaries from, Primaries to);
// Bradford chromatic adaptation of XYZ from one white to another (ICC: D65 -> D50).
[[nodiscard]] Mat3 BradfordAdaptation(const Vec3& srcWhiteXyz, const Vec3& dstWhiteXyz);
// The ICC profile connection space white (D50) as the ICC specification fixes it.
inline constexpr Vec3 kIccD50 = {0.9642, 1.0, 0.8249};

// Transfer functions. Encode: linear -> signal; Decode: signal -> linear.
[[nodiscard]] double SrgbEncode(double linear); // clamps to [0, 1]
[[nodiscard]] double SrgbDecode(double signal);
[[nodiscard]] double PqEncode(double nits);     // ST 2084 inverse EOTF, nits clamped to [0, 10000]
[[nodiscard]] double PqDecode(double signal);   // ST 2084 EOTF, nits
[[nodiscard]] double HlgOetf(double scene);     // BT.2100 OETF, scene light in [0, 1]
[[nodiscard]] double HlgInverseOetf(double signal);
// BT.2100 HLG system gamma for a display of peak Lw nits (1.2 at 1000 nits).
[[nodiscard]] double HlgSystemGamma(double peakNits);

struct EncodeParams
{
    double paperWhiteNits = 203.0; // BT.2408 reference white
    double peakNits       = 1000.0;
};

// Linear Rec.709 (1.0 = paper white) -> the colour space's signal, and back. Integer
// targets want [0, 1]: Encode clamps to it for the sRGB-curve, PQ and HLG spaces; the linear
// spaces and scRGB are returned unclamped (negative after a gamut change, above 1 for HDR).
class PixelEncoder
{
public:
    PixelEncoder(ColorSpace color, EncodeParams params);

    [[nodiscard]] Vec3 Encode(const Vec3& rec709) const;
    [[nodiscard]] Vec3 Decode(const Vec3& signal) const;
    // Display light in nits of an input pixel, in the target primaries (content light level).
    [[nodiscard]] Vec3 Nits(const Vec3& rec709) const;
    [[nodiscard]] ColorSpace Color() const { return m_color; }

private:
    ColorSpace   m_color;
    EncodeParams m_params;
    Mat3         m_toTarget{};
    Mat3         m_fromTarget{};
};

} // namespace bhr::image
