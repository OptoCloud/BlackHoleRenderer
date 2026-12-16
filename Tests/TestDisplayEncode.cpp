// TestDisplayEncode.cpp - the display encode math of Post/PostDisplayEncode.hlsli (through
// PostProcessCore/DisplayEncode.h) against closed forms evaluated in double: PQ (SMPTE
// ST 2084) golden values and round trips, scRGB, the BT.709 -> BT.2020 matrix, the highlight
// curve to a display's peak (h = 1 is today's Reinhard bit for bit) and the composition of
// the UI layer over the scene. The GPU encode pass runs the same source (TestGpuDisplay.cpp).
//
// Tolerances (fp32 against double):
//   - PQ E: the base (c1 + c2 y^m1) / (1 + c3 y^m1) carries a few ulp of relative error
//     (pow, two multiply-adds, a divide: about 5 x 2^-24 = 3e-7); the exponent m2 = 78.8
//     multiplies it, so |dE| <= 79 x 3e-7 x E = 2.4e-5 E. Bound used: 3e-5 E + 1e-7. That is
//     0.03 of a 10-bit code, and every golden code below lies at least 0.04 codes from a
//     rounding boundary, so the codes must match exactly.
//   - PQ round trip: decoding computes (ep - c1) / (c2 - c3 ep) from ep = E^(1/m2), which
//     carries a few ulp; both terms cancel (the numerator near black, the denominator near
//     10000 nits), and the outer power 1/m1 = 6.28 multiplies relative errors, so the
//     relative error of the nits is (1/m1) (ep / (ep - c1) + c3 ep / (c2 - c3 ep)) x delta.
//     Bound used: that amplification, evaluated per sample, with delta = 8 ulp (2^-21).

#include <gtest/gtest.h>

#include "PostProcessCore/DisplayEncode.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

using namespace bhr;
using post::float3;
using post::float4;

namespace {

// ST 2084 in double, from the standard's rationals.
double PqRef(double nits)
{
    const double m1 = 2610.0 / 16384.0, m2 = 2523.0 / 4096.0 * 128.0;
    const double c1 = 3424.0 / 4096.0, c2 = 2413.0 / 4096.0 * 32.0, c3 = 2392.0 / 4096.0 * 32.0;
    const double ym = std::pow(std::clamp(nits / 10000.0, 0.0, 1.0), m1);
    return std::pow((c1 + c2 * ym) / (1.0 + c3 * ym), m2);
}

double PqTol(double e) { return 3e-5 * e + 1e-7; }

struct Golden { double nits, e; uint32_t code; };
// Computed in double from the standard's constants; 80 nits = code 497 is the Windows
// documentation's "scRGB (1,1,1) = HDR10 (497,497,497)".
constexpr Golden kPqGolden[] = {
    {0.0, 0.000001, 0},      {0.005, 0.015076, 15},  {0.1, 0.062337, 64},    {1.0, 0.149946, 153},
    {10.0, 0.299699, 307},   {80.0, 0.485857, 497},  {100.0, 0.508078, 520}, {200.0, 0.579133, 592},
    {203.0, 0.580689, 594},  {400.0, 0.652579, 668}, {1000.0, 0.751827, 769}, {4000.0, 0.902572, 923},
    {10000.0, 1.0, 1023},
};

TEST(DisplayEncode, PqGoldenValuesAndCodes)
{
    for (const Golden& g : kPqGolden)
    {
        const float e = post::PqEncode(static_cast<float>(g.nits));
        // The table is rounded to 6 decimals: half a unit of that on top of the fp32 bound.
        EXPECT_NEAR(e, g.e, PqTol(g.e) + 5e-7) << g.nits << " nits";
        EXPECT_EQ(post::Code10(e), g.code) << g.nits << " nits";
        EXPECT_FLOAT_EQ(post::ScRgbFromNits(static_cast<float>(g.nits)), static_cast<float>(g.nits / 80.0));
    }
}

TEST(DisplayEncode, PqMatchesClosedFormInDouble)
{
    for (double lg = -4.0; lg <= 4.0; lg += 1.0 / 64.0)
    {
        const double nits = std::pow(10.0, lg);
        const double ref = PqRef(nits);
        EXPECT_NEAR(post::PqEncode(static_cast<float>(nits)), ref, PqTol(ref)) << nits << " nits";
    }
    EXPECT_EQ(post::PqEncode(-5.0f), post::PqEncode(0.0f));         // clamped below
    EXPECT_EQ(post::PqEncode(20000.0f), post::PqEncode(10000.0f));  // and above
}

TEST(DisplayEncode, PqRoundTripsAndIsMonotonic)
{
    float prev = -1.0f;
    for (double lg = -3.0; lg <= 4.0; lg += 1.0 / 128.0)
    {
        const double nits = std::pow(10.0, lg);
        const float e = post::PqEncode(static_cast<float>(nits));
        const double back = post::PqDecode(e);
        const double m1 = 2610.0 / 16384.0, m2 = 2523.0 / 4096.0 * 128.0;
        const double c1 = 3424.0 / 4096.0, c2 = 2413.0 / 4096.0 * 32.0, c3 = 2392.0 / 4096.0 * 32.0;
        const double ep = std::pow(PqRef(nits), 1.0 / m2);
        const double gain = (ep / (ep - c1) + c3 * ep / (c2 - c3 * ep)) / m1;
        EXPECT_NEAR(back / nits, 1.0, gain * std::ldexp(1.0, -21)) << nits << " nits";
        EXPECT_GT(e, prev) << nits << " nits";
        prev = e;
    }
    EXPECT_NEAR(post::PqDecode(1.0f), 10000.0f, 10000.0f * 1e-3f);   // gain 754 x 2^-21
    EXPECT_NEAR(post::PqDecode(0.0f), 0.0f, 1e-6f);
}

TEST(DisplayEncode, Rec2020MatrixKeepsWhite)
{
    const float3 w = post::Rec709ToRec2020(float3(1.0f));
    for (int c = 0; c < 3; ++c)
        EXPECT_NEAR(w[c], 1.0f, 1e-6f) << "row " << c;
    // BT.709 primaries are inside BT.2020: every coefficient is positive.
    for (int p = 0; p < 3; ++p)
    {
        float3 in(0.0f);
        in[p] = 1.0f;
        const float3 out = post::Rec709ToRec2020(in);
        for (int c = 0; c < 3; ++c)
            EXPECT_GT(out[c], 0.0f);
    }
    // Pure BT.709 red in BT.2020 (ITU-R BT.2087): 0.6274, 0.0691, 0.0164.
    const float3 red = post::Rec709ToRec2020(float3(1.0f, 0.0f, 0.0f));
    EXPECT_NEAR(red.x, 0.6274, 1e-4);
    EXPECT_NEAR(red.y, 0.0691, 1e-4);
    EXPECT_NEAR(red.z, 0.0164, 1e-4);
}

// h = 1 must be the SDR curve exactly as the display pass and the composite write it.
TEST(DisplayEncode, HeadroomOneIsReinhardBitForBit)
{
    std::vector<float> xs = {0.0f, 1e-30f, 1e-8f, 1e-3f, 0.18f, 0.5f, 1.0f, 2.0f, 37.25f, 1e4f, 1e20f};
    for (float x = 1e-6f; x < 1e6f; x *= 1.0137f)
        xs.push_back(x);
    for (float x : xs)
    {
        const float3 in(x, x * 0.5f, x * 3.0f);
        const float3 want = in / (in + 1.0f);
        const float3 got = post::TonemapReinhardH(in, 1.0f);
        EXPECT_EQ(std::memcmp(&want, &got, sizeof(float3)), 0) << x;
        // A headroom below 1 (paper white above the peak) is the SDR curve too.
        const float3 low = post::TonemapReinhardH(in, 0.5f);
        EXPECT_EQ(std::memcmp(&want, &low, sizeof(float3)), 0) << x;
    }
}

// x / (1 + x / h): slope 1 at 0, monotonic, asymptote h; the design table at h = 5 with a
// 200 nit paper white (1000 nit peak): relative value, then the PQ code of its nits.
TEST(DisplayEncode, HeadroomCurveAndNitsTable)
{
    const float h = post::DisplayHeadroom(1000.0f, 200.0f);
    ASSERT_FLOAT_EQ(h, 5.0f);
    struct Row { float x, rel; uint32_t code; };
    const Row rows[] = {
        {0.0039f, 0.0038970f, 141}, {0.0156f, 0.0155515f, 221}, {0.0625f, 0.0617284f, 324},
        {0.18f, 0.1737452f, 416},   {0.5f, 0.4545455f, 510},    {1.0f, 0.8333333f, 573},
        {2.0f, 1.4285714f, 631},    {4.0f, 2.2222222f, 679},    {8.0f, 3.0769231f, 715},
        {16.0f, 3.8095238f, 739},   {64.0f, 4.6376812f, 761},   {256.0f, 4.9042146f, 767},
        {4096.0f, 4.9939039f, 769},
    };
    for (const Row& r : rows)
    {
        const float d = post::TonemapReinhardH(float3(r.x), h).x;
        EXPECT_NEAR(d, r.rel, 4e-7f * r.rel + 1e-7f) << "x = " << r.x;
        EXPECT_EQ(post::Code10(post::PqEncode(d * 200.0f)), r.code) << "x = " << r.x;
    }
    float prev = -1.0f;
    for (float x = 0.0f; x < 1e5f; x = x * 1.05f + 1e-4f)
    {
        const float d = post::TonemapReinhardH(float3(x), h).x;
        EXPECT_GE(d, prev);
        EXPECT_LT(d, h);
        prev = d;
    }
    EXPECT_NEAR(post::TonemapReinhardH(float3(1e-4f), h).x / 1e-4f, 1.0f, 1e-4f / h * 1.01f);
    EXPECT_NEAR(post::TonemapReinhardH(float3(1e9f), h).x, h, 1e-6f * h);
}

TEST(DisplayEncode, HeadroomOfDisplay)
{
    EXPECT_EQ(post::DisplayHeadroom(0.0f, 200.0f), 1.0f);    // peak unknown
    EXPECT_EQ(post::DisplayHeadroom(800.0f, 0.0f), 1.0f);    // paper white unknown
    EXPECT_EQ(post::DisplayHeadroom(150.0f, 200.0f), 1.0f);  // paper white above the peak
    EXPECT_FLOAT_EQ(post::DisplayHeadroom(800.0f, 200.0f), 4.0f);
}

// The sRGB encoding of the deeper SDR swapchains is today's transfer function, only rounded
// to 10 bits instead of 8: every 8-bit code is a 10-bit code times 1023/255 within half a
// 10-bit step, and the 10-bit steps are four times finer.
TEST(DisplayEncode, SrgbEncodingMatchesTheEightBitPath)
{
    for (int i = 0; i <= 1000; ++i)
    {
        const float l = static_cast<float>(i) / 1000.0f;
        const float3 e = post::ComposeAndEncode(float3(l), float4(0.0f), 200.0f, 200.0f, post::kEncodeSrgb);
        EXPECT_EQ(e.x, post::DitherSrgbEncode(l)) << l;
        const double e10 = post::Code10(e.x) / 1023.0, e8 = std::floor(e.x * 255.0f + 0.5f) / 255.0;
        EXPECT_LE(std::fabs(e10 - e.x), 0.5 / 1023.0 + 1e-7);
        EXPECT_LE(std::fabs(e8 - e.x), 0.5 / 255.0 + 1e-7);
    }
    // Values outside [0, 1] clip as the 8-bit swapchain clips them; the white levels are ignored.
    EXPECT_EQ(post::ComposeAndEncode(float3(3.0f), float4(0.0f), 80.0f, 80.0f, post::kEncodeSrgb).x,
              post::DitherSrgbEncode(1.0f));
    EXPECT_EQ(post::ComposeAndEncode(float3(-1.0f), float4(0.0f), 80.0f, 80.0f, post::kEncodeSrgb).x, 0.0f);
}

// A stored 10-bit value becomes its code whether the GPU rounds the float to nearest or
// toward zero.
TEST(DisplayEncode, Unorm10StoreSurvivesBothRoundings)
{
    for (int i = 0; i <= 4096; ++i)
    {
        const float e = static_cast<float>(i) / 4096.0f;
        const float s = post::Unorm10Store(e) * 1023.0f;
        const uint32_t want = post::Code10(e);
        EXPECT_EQ(static_cast<uint32_t>(std::min(std::floor(s + 0.5f), 1023.0f)), want) << e;
        EXPECT_EQ(static_cast<uint32_t>(std::min(std::floor(s), 1023.0f)), want) << e;
    }
}

// The UI layer (premultiplied, linear) over the scene: opaque UI shows only the UI at its
// white level, transparent UI only the scene at paper white, half cover mixes in nits.
TEST(DisplayEncode, UiComposesOverTheSceneInNits)
{
    const float pw = 240.0f, uw = 160.0f;
    const float3 sc = post::ComposeAndEncode(float3(1.0f), float4(0.0f), pw, uw, post::kEncodeScRgb);
    EXPECT_FLOAT_EQ(sc.x, pw / 80.0f);
    const float3 opaque = post::ComposeAndEncode(float3(5.0f), float4(1.0f), pw, uw, post::kEncodeScRgb);
    EXPECT_FLOAT_EQ(opaque.y, uw / 80.0f);
    const float3 half = post::ComposeAndEncode(float3(1.0f), float4(0.25f, 0.25f, 0.25f, 0.5f), pw, uw,
                                               post::kEncodeScRgb);
    EXPECT_FLOAT_EQ(half.z, (0.25f * uw + 0.5f * pw) / 80.0f);

    // HDR10: paper white 80 nits is code 497 on every channel (white stays white in BT.2020).
    const float3 pq = post::ComposeAndEncode(float3(1.0f), float4(0.0f), 80.0f, 80.0f, post::kEncodeHdr10);
    for (int c = 0; c < 3; ++c)
        EXPECT_EQ(post::Code10(pq[c]), 497u) << c;
    // Negative scene values (out of gamut noise) never reach the encoders.
    const float3 neg = post::ComposeAndEncode(float3(-1.0f), float4(0.0f), 80.0f, 80.0f, post::kEncodeHdr10);
    EXPECT_EQ(post::Code10(neg.x), 0u);
}

} // namespace
