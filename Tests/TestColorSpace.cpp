// TestColorSpace.cpp - Assets/ColorSpace and Assets/IccProfile against closed forms and
// published values: RGB <-> XYZ luminance rows (BT.709, BT.2020), the BT.2087 709 -> 2020
// matrix, the 709 -> P3-D65 matrix, Bradford white mapping, the sRGB curve at its knee, PQ
// golden values (the table of TestDisplayEncode.cpp) and HLG reference points (BT.2100,
// BT.2408), per-space encode/decode round trips, and the structure of the ICC profiles.
//
// Tolerances:
//   - matrices derived in double from the same chromaticities as the published tables:
//     the tables are rounded to 7 (BT.2087) or 6 (P3) decimals, so half a unit of that;
//     the luminance rows are published to 4 decimals (5e-5).
//   - closed-form identities (white maps to white, M M^-1 = I, round trips): a few hundred
//     ulp of double, 1e-12 (1e-9 for the PQ / HLG round trips: their powers 1/m1 = 6.3 and
//     the exp of the HLG log branch amplify rounding).
//   - ICC s15Fixed16 values: each rounded to 1/65536, a sum of three to 1.5/65536.

#include <gtest/gtest.h>

#include "Assets/ColorSpace.h"
#include "Assets/IccProfile.h"
#include "PostProcessCore/DisplayEncode.h"

#include <algorithm>
#include <cmath>
#include <string>

using namespace bhr::image;

namespace {

void ExpectMatNear(const Mat3& m, const Mat3& ref, double tol, const char* what)
{
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            EXPECT_NEAR(m[i][j], ref[i][j], tol) << what << " [" << i << "][" << j << "]";
}

uint32_t BeU32(const std::vector<uint8_t>& b, size_t at)
{
    return (uint32_t{b[at]} << 24) | (uint32_t{b[at + 1]} << 16) | (uint32_t{b[at + 2]} << 8) | b[at + 3];
}

double BeS15(const std::vector<uint8_t>& b, size_t at)
{
    return static_cast<double>(static_cast<int32_t>(BeU32(b, at))) / 65536.0;
}

std::string Sig(const std::vector<uint8_t>& b, size_t at) { return std::string(b.begin() + at, b.begin() + at + 4); }

// Offset of a tag's data in a profile, or 0.
size_t FindTag(const std::vector<uint8_t>& p, const std::string& sig)
{
    const uint32_t n = BeU32(p, 128);
    for (uint32_t i = 0; i < n; ++i)
        if (Sig(p, 132 + i * 12) == sig)
            return BeU32(p, 132 + i * 12 + 4);
    return 0;
}

} // namespace

TEST(ColorSpace, LuminanceRowsMatchThePublishedCoefficients)
{
    const Mat3 m709 = RgbToXyz(PrimariesOf(Primaries::Rec709));
    EXPECT_NEAR(m709[1][0], 0.2126, 5e-5);
    EXPECT_NEAR(m709[1][1], 0.7152, 5e-5);
    EXPECT_NEAR(m709[1][2], 0.0722, 5e-5);
    const Mat3 m2020 = RgbToXyz(PrimariesOf(Primaries::Rec2020));
    EXPECT_NEAR(m2020[1][0], 0.2627, 5e-5);
    EXPECT_NEAR(m2020[1][1], 0.6780, 5e-5);
    EXPECT_NEAR(m2020[1][2], 0.0593, 5e-5);
}

TEST(ColorSpace, ConversionMatricesMatchPublishedValues)
{
    // ITU-R BT.2087 (the same digits as Shaders/Post/PostDisplayEncode.hlsli).
    const Mat3 bt2087 = {{{0.6274039, 0.3292830, 0.0433131},
                          {0.0690973, 0.9195404, 0.0113623},
                          {0.0163914, 0.0880133, 0.8955953}}};
    ExpectMatNear(ConversionMatrix(Primaries::Rec709, Primaries::Rec2020), bt2087, 5e-8, "709->2020");
    const Mat3 p3 = {{{0.822462, 0.177538, 0.0}, {0.033194, 0.966806, 0.0}, {0.017083, 0.072397, 0.910520}}};
    ExpectMatNear(ConversionMatrix(Primaries::Rec709, Primaries::DisplayP3), p3, 5e-7, "709->P3");
}

TEST(ColorSpace, MatricesKeepWhiteAndInvert)
{
    const Mat3 identity = {{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    for (Primaries a : {Primaries::Rec709, Primaries::DisplayP3, Primaries::Rec2020})
        for (Primaries b : {Primaries::Rec709, Primaries::DisplayP3, Primaries::Rec2020})
        {
            const Mat3 m = ConversionMatrix(a, b);
            const Vec3 w = Apply(m, {1.0, 1.0, 1.0});
            for (double c : w)
                EXPECT_NEAR(c, 1.0, 1e-12);
            ExpectMatNear(Multiply(m, Inverse(m)), identity, 1e-12, "M M^-1");
        }
    const Mat3 rgb2xyz = RgbToXyz(PrimariesOf(Primaries::Rec709));
    const Vec3 white = Apply(rgb2xyz, {1.0, 1.0, 1.0});
    const Vec3 d65 = WhiteXyz({0.3127, 0.3290});
    for (int i = 0; i < 3; ++i)
        EXPECT_NEAR(white[i], d65[i], 1e-12);
}

TEST(ColorSpace, BradfordMapsTheSourceWhiteOntoTheTarget)
{
    const Vec3 d65 = WhiteXyz({0.3127, 0.3290});
    const Vec3 out = Apply(BradfordAdaptation(d65, kIccD50), d65);
    for (int i = 0; i < 3; ++i)
        EXPECT_NEAR(out[i], kIccD50[i], 1e-12);
}

TEST(ColorSpace, SrgbCurveKnownValues)
{
    EXPECT_EQ(SrgbEncode(0.0), 0.0);
    EXPECT_NEAR(SrgbEncode(1.0), 1.0, 1e-12);
    // The linear segment ends at 0.0031308 -> 0.04045 (12.92 x 0.0031308 = 0.0404499);
    // both branches meet there to the precision of the standard's rounded constants.
    EXPECT_NEAR(SrgbEncode(0.0031308), 0.0404499, 1e-7);
    EXPECT_NEAR(1.055 * std::pow(0.0031308, 1.0 / 2.4) - 0.055, 0.0404499, 1e-6);
    EXPECT_NEAR(SrgbEncode(0.18), 0.461356, 1e-6); // 18 % grey
    EXPECT_NEAR(SrgbDecode(0.5), 0.214041, 1e-6);
    for (double v = 0.0; v <= 1.0; v += 1.0 / 64.0)
        EXPECT_NEAR(SrgbDecode(SrgbEncode(v)), v, 1e-12) << v;
}

TEST(ColorSpace, PqGoldenValuesAndSharedHeader)
{
    // Golden values of TestDisplayEncode.cpp (double, rounded to 6 decimals).
    struct G { double nits, e; };
    for (const G g : {G{0.005, 0.015076}, G{1.0, 0.149946}, G{80.0, 0.485857}, G{100.0, 0.508078},
                      G{203.0, 0.580689}, G{1000.0, 0.751827}, G{4000.0, 0.902572}, G{10000.0, 1.0}})
    {
        EXPECT_NEAR(PqEncode(g.nits), g.e, 5e-7) << g.nits;
        // The fp32 shader/CPU header within its own bound (TestDisplayEncode.cpp).
        EXPECT_NEAR(bhr::post::PqEncode(static_cast<float>(g.nits)), PqEncode(g.nits), 3e-5 * g.e + 1e-7);
    }
    for (double lg = -2.0; lg <= 4.0; lg += 0.125)
    {
        const double nits = std::pow(10.0, lg);
        EXPECT_NEAR(PqDecode(PqEncode(nits)), nits, 1e-9 * nits) << nits;
    }
}

TEST(ColorSpace, HlgReferencePoints)
{
    EXPECT_NEAR(HlgOetf(1.0 / 12.0), 0.5, 1e-15); // the knee: sqrt(3 / 12)
    EXPECT_NEAR(HlgOetf(1.0), 1.0, 1e-6);          // the constants are rounded to 8 digits
    EXPECT_NEAR(HlgSystemGamma(1000.0), 1.2, 1e-15);
    for (double e = 0.0; e <= 1.0; e += 1.0 / 64.0)
        EXPECT_NEAR(HlgInverseOetf(HlgOetf(e)), e, 1e-12) << e;
    // BT.2408: reference white (203 nits) on a 1000-nit HLG display is a 75 % signal; the
    // report rounds it, the exact value from the formulas is 0.7499.
    const PixelEncoder hlg(ColorSpace::Rec2020Hlg, {203.0, 1000.0});
    const Vec3 e = hlg.Encode({1.0, 1.0, 1.0});
    for (double c : e)
        EXPECT_NEAR(c, 0.75, 5e-4);
}

TEST(ColorSpace, GreysEncodeToTheirKnownSignals)
{
    const EncodeParams lv = {203.0, 1000.0};
    EXPECT_NEAR(PixelEncoder(ColorSpace::Srgb, lv).Encode({1, 1, 1})[1], 1.0, 1e-12);
    EXPECT_NEAR(PixelEncoder(ColorSpace::DisplayP3, lv).Encode({1, 1, 1})[0], 1.0, 1e-12);
    EXPECT_NEAR(PixelEncoder(ColorSpace::Rec2020Pq, lv).Encode({1, 1, 1})[2], 0.580689, 5e-7);
    EXPECT_NEAR(PixelEncoder(ColorSpace::ScRgb, lv).Encode({1, 1, 1})[0], 203.0 / 80.0, 1e-12);
    EXPECT_NEAR(PixelEncoder(ColorSpace::LinearRec2020, lv).Encode({0.5, 0.5, 0.5})[1], 0.5, 1e-12);
}

TEST(ColorSpace, EveryEncoderRoundTrips)
{
    const EncodeParams lv = {203.0, 1000.0};
    for (const ColorSpaceInfo& ci : AllColorSpaces())
    {
        const PixelEncoder enc(ci.id, lv);
        // In-gamut Rec.709 values; SDR curves stop at 1, HLG at the peak (4.9 x paper white).
        const double top = (ci.transfer == Transfer::Srgb) ? 1.0 : 4.0;
        int checked = 0;
        for (int i = 0; i < 125; ++i)
        {
            const Vec3 in = {top * (i % 5) / 4.0, top * ((i / 5) % 5) / 4.0, top * (i / 25) / 4.0};
            const Vec3 sig = enc.Encode(in);
            // HLG's OOTF caps a saturated colour's display light below the peak (pure Rec.2020
            // blue reaches 1000 x 0.0593^0.2 = 568 nits at a 1000-nit peak), so a bright saturated
            // input clips to signal 1 and cannot round-trip: such samples are skipped.
            if (ci.transfer == Transfer::Hlg && std::max({sig[0], sig[1], sig[2]}) >= 1.0 - 1e-6)
                continue;
            ++checked;
            const Vec3 back = enc.Decode(sig);
            for (int c = 0; c < 3; ++c)
                EXPECT_NEAR(back[c], in[c], 1e-9 * std::max(1.0, in[c])) << ci.key << " " << i << " " << c;
        }
        EXPECT_GE(checked, 60) << ci.key;
    }
}

TEST(ColorSpace, KeysAndCodePointsRoundTrip)
{
    for (const ColorSpaceInfo& ci : AllColorSpaces())
    {
        EXPECT_EQ(ParseColorSpace(ci.key), ci.id) << ci.key;
        const auto back = ColorSpaceFromCicp(ci.cicpPrimaries, ci.cicpTransfer);
        ASSERT_TRUE(back.has_value()) << ci.key;
        EXPECT_EQ(*back, ci.id == ColorSpace::ScRgb ? ColorSpace::LinearRec709 : ci.id) << ci.key;
    }
    EXPECT_FALSE(ParseColorSpace("rec709").has_value());
}

TEST(IccProfile, HeaderAndTagTableAreWellFormed)
{
    for (ColorSpace c : {ColorSpace::Srgb, ColorSpace::DisplayP3, ColorSpace::LinearRec709, ColorSpace::LinearRec2020,
                         ColorSpace::ScRgb})
    {
        const std::vector<uint8_t> p = BuildIccProfile(c);
        ASSERT_GT(p.size(), 132u);
        EXPECT_EQ(BeU32(p, 0), p.size());
        EXPECT_EQ(p.size() % 4, 0u);
        EXPECT_EQ(BeU32(p, 8), 0x04300000u);
        EXPECT_EQ(Sig(p, 12), "mntr");
        EXPECT_EQ(Sig(p, 16), "RGB ");
        EXPECT_EQ(Sig(p, 20), "XYZ ");
        EXPECT_EQ(Sig(p, 36), "acsp");
        for (int i = 0; i < 3; ++i)
            EXPECT_NEAR(BeS15(p, 68 + 4 * static_cast<size_t>(i)), kIccD50[i], 0.5 / 65536.0);
        const uint32_t n = BeU32(p, 128);
        EXPECT_EQ(n, 10u);
        for (uint32_t i = 0; i < n; ++i)
        {
            const uint32_t off = BeU32(p, 132 + i * 12 + 4), size = BeU32(p, 132 + i * 12 + 8);
            EXPECT_EQ(off % 4, 0u);
            EXPECT_LE(off + size, p.size());
            EXPECT_GE(off, 132 + n * 12);
        }
        for (const char* tag : {"desc", "cprt", "wtpt", "chad", "rXYZ", "gXYZ", "bXYZ", "rTRC", "gTRC", "bTRC"})
            EXPECT_NE(FindTag(p, tag), 0u) << tag;
    }
    EXPECT_TRUE(BuildIccProfile(ColorSpace::Rec2020Pq).empty());
    EXPECT_TRUE(BuildIccProfile(ColorSpace::Rec2020Hlg).empty());
}

TEST(IccProfile, ColorantsSumToD50AndAdaptBackToThePrimaries)
{
    const Vec3 d65 = WhiteXyz({0.3127, 0.3290});
    const Mat3 back = Inverse(BradfordAdaptation(d65, kIccD50));
    for (ColorSpace c : {ColorSpace::Srgb, ColorSpace::DisplayP3, ColorSpace::LinearRec2020})
    {
        const std::vector<uint8_t> p = BuildIccProfile(c);
        Vec3 sum{};
        const PrimariesXy& prim = PrimariesOf(Info(c).primaries);
        const std::array<Chromaticity, 3> xy = {prim.r, prim.g, prim.b};
        int k = 0;
        for (const char* tag : {"rXYZ", "gXYZ", "bXYZ"})
        {
            const size_t at = FindTag(p, tag);
            ASSERT_EQ(Sig(p, at), "XYZ ");
            const Vec3 xyz = {BeS15(p, at + 8), BeS15(p, at + 12), BeS15(p, at + 16)};
            for (int i = 0; i < 3; ++i)
                sum[i] += xyz[i];
            // Undo the adaptation: the D65 colorant's chromaticity is the primary's. The
            // fixed-point rounding (1/65536 on values ~0.1..0.7) moves x, y by < 1e-4.
            const Vec3 x65 = Apply(back, xyz);
            const double s = x65[0] + x65[1] + x65[2];
            EXPECT_NEAR(x65[0] / s, xy[k].x, 1e-4) << Info(c).key << " " << tag;
            EXPECT_NEAR(x65[1] / s, xy[k].y, 1e-4) << Info(c).key << " " << tag;
            ++k;
        }
        for (int i = 0; i < 3; ++i)
            EXPECT_NEAR(sum[i], kIccD50[i], 1.5 / 65536.0) << Info(c).key;
    }
}

TEST(IccProfile, CurvesAreTheSrgbParametricOrIdentity)
{
    const std::vector<uint8_t> s = BuildIccProfile(ColorSpace::Srgb);
    const size_t at = FindTag(s, "rTRC");
    ASSERT_EQ(Sig(s, at), "para");
    EXPECT_EQ(BeU32(s, at + 8) >> 16, 3u);
    EXPECT_NEAR(BeS15(s, at + 12), 2.4, 0.5 / 65536.0);
    EXPECT_NEAR(BeS15(s, at + 16), 1.0 / 1.055, 0.5 / 65536.0);
    EXPECT_NEAR(BeS15(s, at + 20), 0.055 / 1.055, 0.5 / 65536.0);
    EXPECT_NEAR(BeS15(s, at + 24), 1.0 / 12.92, 0.5 / 65536.0);
    EXPECT_NEAR(BeS15(s, at + 28), 0.04045, 0.5 / 65536.0);
    EXPECT_EQ(FindTag(s, "gTRC"), at); // shared data

    const std::vector<uint8_t> l = BuildIccProfile(ColorSpace::LinearRec709);
    const size_t lat = FindTag(l, "rTRC");
    EXPECT_EQ(BeU32(l, lat + 8) >> 16, 0u);
    EXPECT_EQ(BeS15(l, lat + 12), 1.0);
}
