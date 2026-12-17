// Assets/ColorSpace.cpp - see ColorSpace.h.
//
// References: IEC 61966-2-1 (sRGB), ITU-R BT.709, BT.2020, BT.2100 (PQ, HLG, HLG OOTF),
// SMPTE ST 2084, SMPTE EG 432-1 (P3-D65), ITU-T H.273 (code points), ICC.1:2022 (D50 PCS).

#include "Assets/ColorSpace.h"

#include <algorithm>
#include <cmath>

namespace bhr::image {

namespace {

constexpr std::array<ColorSpaceInfo, 7> kSpaces = {{
    {ColorSpace::Srgb, "srgb", "sRGB", Primaries::Rec709, Transfer::Srgb, false, false, 1, 13},
    {ColorSpace::DisplayP3, "display-p3", "Display P3", Primaries::DisplayP3, Transfer::Srgb, false, false, 12, 13},
    {ColorSpace::LinearRec709, "lin-rec709", "Linear Rec.709", Primaries::Rec709, Transfer::Linear, false, false, 1, 8},
    {ColorSpace::LinearRec2020, "lin-rec2020", "Linear Rec.2020", Primaries::Rec2020, Transfer::Linear, false, false, 9, 8},
    {ColorSpace::Rec2020Pq, "rec2020-pq", "Rec.2020 PQ (HDR10)", Primaries::Rec2020, Transfer::Pq, true, false, 9, 16},
    {ColorSpace::Rec2020Hlg, "rec2020-hlg", "Rec.2020 HLG", Primaries::Rec2020, Transfer::Hlg, true, false, 9, 18},
    {ColorSpace::ScRgb, "scrgb", "scRGB (linear, 1.0 = 80 nits)", Primaries::Rec709, Transfer::Linear, true, true, 1, 8},
}};

constexpr PrimariesXy kRec709 = {{0.640, 0.330}, {0.300, 0.600}, {0.150, 0.060}, {0.3127, 0.3290}};
constexpr PrimariesXy kP3D65 = {{0.680, 0.320}, {0.265, 0.690}, {0.150, 0.060}, {0.3127, 0.3290}};
constexpr PrimariesXy kRec2020 = {{0.708, 0.292}, {0.170, 0.797}, {0.131, 0.046}, {0.3127, 0.3290}};

// ST 2084 constants (exact rationals of the standard).
constexpr double kPqM1 = 2610.0 / 16384.0;
constexpr double kPqM2 = 2523.0 / 4096.0 * 128.0;
constexpr double kPqC1 = 3424.0 / 4096.0;
constexpr double kPqC2 = 2413.0 / 4096.0 * 32.0;
constexpr double kPqC3 = 2392.0 / 4096.0 * 32.0;

// BT.2100 HLG constants.
constexpr double kHlgA = 0.17883277;
constexpr double kHlgB = 1.0 - 4.0 * kHlgA;
const double kHlgC = 0.5 - kHlgA * std::log(4.0 * kHlgA);

// BT.2100 luminance of Rec.2020 RGB (the HLG OOTF works on it).
constexpr Vec3 kRec2020Luma = {0.2627, 0.6780, 0.0593};

constexpr double kScRgbNits = 80.0; // scRGB 1.0

Vec3 Xyz(Chromaticity c) { return {c.x / c.y, 1.0, (1.0 - c.x - c.y) / c.y}; }

double Dot(const Vec3& a, const Vec3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

} // namespace

std::span<const ColorSpaceInfo> AllColorSpaces() { return kSpaces; }

const ColorSpaceInfo& Info(ColorSpace c)
{
    for (const ColorSpaceInfo& i : kSpaces)
        if (i.id == c)
            return i;
    return kSpaces[0];
}

std::optional<ColorSpace> ParseColorSpace(std::string_view key)
{
    for (const ColorSpaceInfo& i : kSpaces)
        if (i.key == key)
            return i.id;
    return std::nullopt;
}

std::optional<ColorSpace> ColorSpaceFromCicp(uint8_t primaries, uint8_t transfer)
{
    for (const ColorSpaceInfo& i : kSpaces)
        if (i.cicpPrimaries == primaries && i.cicpTransfer == transfer)
            return i.id; // first match: LinearRec709 before ScRgb
    return std::nullopt;
}

const PrimariesXy& PrimariesOf(Primaries p)
{
    switch (p)
    {
    case Primaries::DisplayP3: return kP3D65;
    case Primaries::Rec2020: return kRec2020;
    case Primaries::Rec709: break;
    }
    return kRec709;
}

Vec3 WhiteXyz(Chromaticity white) { return Xyz(white); }

Mat3 Multiply(const Mat3& a, const Mat3& b)
{
    Mat3 r{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            r[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j];
    return r;
}

Vec3 Apply(const Mat3& m, const Vec3& v) { return {Dot(m[0], v), Dot(m[1], v), Dot(m[2], v)}; }

Mat3 Inverse(const Mat3& m)
{
    const double c00 = m[1][1] * m[2][2] - m[1][2] * m[2][1];
    const double c01 = m[1][2] * m[2][0] - m[1][0] * m[2][2];
    const double c02 = m[1][0] * m[2][1] - m[1][1] * m[2][0];
    const double det = m[0][0] * c00 + m[0][1] * c01 + m[0][2] * c02;
    const double s = 1.0 / det;
    return {{
        {c00 * s, (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * s, (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * s},
        {c01 * s, (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * s, (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * s},
        {c02 * s, (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * s, (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * s},
    }};
}

// The columns are the primaries' XYZ, scaled so that RGB (1, 1, 1) is the white with Y = 1.
Mat3 RgbToXyz(const PrimariesXy& p)
{
    const Vec3 r = Xyz(p.r), g = Xyz(p.g), b = Xyz(p.b);
    const Mat3 cols = {{{r[0], g[0], b[0]}, {r[1], g[1], b[1]}, {r[2], g[2], b[2]}}};
    const Vec3 s = Apply(Inverse(cols), Xyz(p.white));
    Mat3 m{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            m[i][j] = cols[i][j] * s[j];
    return m;
}

Mat3 ConversionMatrix(Primaries from, Primaries to)
{
    return Multiply(Inverse(RgbToXyz(PrimariesOf(to))), RgbToXyz(PrimariesOf(from)));
}

Mat3 BradfordAdaptation(const Vec3& srcWhiteXyz, const Vec3& dstWhiteXyz)
{
    constexpr Mat3 kBradford = {{{0.8951, 0.2664, -0.1614}, {-0.7502, 1.7135, 0.0367}, {0.0389, -0.0685, 1.0296}}};
    const Vec3 s = Apply(kBradford, srcWhiteXyz);
    const Vec3 d = Apply(kBradford, dstWhiteXyz);
    const Mat3 scale = {{{d[0] / s[0], 0.0, 0.0}, {0.0, d[1] / s[1], 0.0}, {0.0, 0.0, d[2] / s[2]}}};
    return Multiply(Inverse(kBradford), Multiply(scale, kBradford));
}

double SrgbEncode(double linear)
{
    const double v = std::clamp(linear, 0.0, 1.0);
    return v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1.0 / 2.4) - 0.055;
}

double SrgbDecode(double signal)
{
    const double e = std::clamp(signal, 0.0, 1.0);
    return e <= 0.04045 ? e / 12.92 : std::pow((e + 0.055) / 1.055, 2.4);
}

double PqEncode(double nits)
{
    const double ym = std::pow(std::clamp(nits / 10000.0, 0.0, 1.0), kPqM1);
    return std::pow((kPqC1 + kPqC2 * ym) / (1.0 + kPqC3 * ym), kPqM2);
}

double PqDecode(double signal)
{
    const double ep = std::pow(std::clamp(signal, 0.0, 1.0), 1.0 / kPqM2);
    const double num = std::max(ep - kPqC1, 0.0);
    return 10000.0 * std::pow(num / (kPqC2 - kPqC3 * ep), 1.0 / kPqM1);
}

double HlgOetf(double scene)
{
    const double e = std::clamp(scene, 0.0, 1.0);
    return e <= 1.0 / 12.0 ? std::sqrt(3.0 * e) : kHlgA * std::log(12.0 * e - kHlgB) + kHlgC;
}

double HlgInverseOetf(double signal)
{
    const double e = std::clamp(signal, 0.0, 1.0);
    return e <= 0.5 ? e * e / 3.0 : (std::exp((e - kHlgC) / kHlgA) + kHlgB) / 12.0;
}

double HlgSystemGamma(double peakNits)
{
    return 1.2 + 0.42 * std::log10(std::max(peakNits, 1.0) / 1000.0);
}

PixelEncoder::PixelEncoder(ColorSpace color, EncodeParams params)
    : m_color(color), m_params(params)
{
    m_toTarget = ConversionMatrix(Primaries::Rec709, Info(color).primaries);
    m_fromTarget = Inverse(m_toTarget);
}

Vec3 PixelEncoder::Nits(const Vec3& rec709) const
{
    Vec3 v = Apply(m_toTarget, rec709);
    for (double& c : v)
        c *= m_params.paperWhiteNits;
    return v;
}

Vec3 PixelEncoder::Encode(const Vec3& rec709) const
{
    const Vec3 t = Apply(m_toTarget, rec709);
    Vec3 out{};
    switch (Info(m_color).transfer)
    {
    case Transfer::Srgb:
        for (int i = 0; i < 3; ++i)
            out[i] = SrgbEncode(t[i]);
        return out;
    case Transfer::Linear:
        if (m_color == ColorSpace::ScRgb)
            for (int i = 0; i < 3; ++i)
                out[i] = t[i] * m_params.paperWhiteNits / kScRgbNits;
        else
            out = t;
        return out;
    case Transfer::Pq:
        for (int i = 0; i < 3; ++i)
            out[i] = PqEncode(t[i] * m_params.paperWhiteNits);
        return out;
    case Transfer::Hlg:
    {
        // Display light -> scene light through the inverse BT.2100 OOTF (Lb = 0):
        // Fd = Lw Ys^(gamma - 1) Es, Yd = Lw Ys^gamma.
        const double lw = m_params.peakNits;
        const double gamma = HlgSystemGamma(lw);
        Vec3 fd{};
        for (int i = 0; i < 3; ++i)
            fd[i] = std::clamp(t[i] * m_params.paperWhiteNits, 0.0, lw);
        const double yd = Dot(kRec2020Luma, fd);
        if (!(yd > 0.0))
            return {0.0, 0.0, 0.0};
        const double ys = std::pow(yd / lw, 1.0 / gamma);
        const double k = lw * std::pow(ys, gamma - 1.0);
        for (int i = 0; i < 3; ++i)
            out[i] = HlgOetf(fd[i] / k);
        return out;
    }
    }
    return out;
}

Vec3 PixelEncoder::Decode(const Vec3& signal) const
{
    Vec3 t{};
    switch (Info(m_color).transfer)
    {
    case Transfer::Srgb:
        for (int i = 0; i < 3; ++i)
            t[i] = SrgbDecode(signal[i]);
        break;
    case Transfer::Linear:
        t = signal;
        if (m_color == ColorSpace::ScRgb)
            for (double& c : t)
                c *= kScRgbNits / m_params.paperWhiteNits;
        break;
    case Transfer::Pq:
        for (int i = 0; i < 3; ++i)
            t[i] = PqDecode(signal[i]) / m_params.paperWhiteNits;
        break;
    case Transfer::Hlg:
    {
        const double lw = m_params.peakNits;
        const double gamma = HlgSystemGamma(lw);
        Vec3 es{};
        for (int i = 0; i < 3; ++i)
            es[i] = HlgInverseOetf(signal[i]);
        const double ys = Dot(kRec2020Luma, es);
        const double k = ys > 0.0 ? lw * std::pow(ys, gamma - 1.0) : 0.0;
        for (int i = 0; i < 3; ++i)
            t[i] = es[i] * k / m_params.paperWhiteNits;
        break;
    }
    }
    return Apply(m_fromTarget, t);
}

} // namespace bhr::image
