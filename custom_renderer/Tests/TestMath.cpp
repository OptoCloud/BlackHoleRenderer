#include <gtest/gtest.h>
#include "Utils/Math.h"

#include <cmath>

namespace bhr {

// ---------------------------------------------------------------------------
// BlackbodyToRGB
//
// Tanner Helland approximation; tested against known qualitative color values.
// All output channels must be in [0, 1].
// ---------------------------------------------------------------------------

// Channels must always be clamped to [0, 1]
static void ExpectClamped(Vec3 c)
{
    EXPECT_GE(c.r, 0.0f) << "Red channel below 0";
    EXPECT_LE(c.r, 1.0f) << "Red channel above 1";
    EXPECT_GE(c.g, 0.0f) << "Green channel below 0";
    EXPECT_LE(c.g, 1.0f) << "Green channel above 1";
    EXPECT_GE(c.b, 0.0f) << "Blue channel below 0";
    EXPECT_LE(c.b, 1.0f) << "Blue channel above 1";
}

TEST(BlackbodyToRGB, OutputAlwaysClamped)
{
    for (float k : {500.f, 1000.f, 1900.f, 3000.f, 6500.f, 10000.f, 20000.f, 40000.f, 60000.f})
        ExpectClamped(BlackbodyToRGB(k));
}

// At 1900K (t = 19): blue channel is exactly at its lower boundary.
// For t <= 19 the blue branch returns 0; the clamp pins it there.
TEST(BlackbodyToRGB, CoolBlueIsZero)
{
    Vec3 c = BlackbodyToRGB(1900.f);  // t = 19 exactly
    EXPECT_FLOAT_EQ(c.b, 0.0f);
}

TEST(BlackbodyToRGB, CoolRedIsOne)
{
    // Below 6600K the red channel is 1 before clamping
    Vec3 c = BlackbodyToRGB(1000.f);
    EXPECT_FLOAT_EQ(c.r, 1.0f);
}

TEST(BlackbodyToRGB, HotBlueIsOne)
{
    // At or above 6600K (t >= 66) the blue channel is 1
    Vec3 c = BlackbodyToRGB(6600.f);  // t = 66 exactly
    EXPECT_FLOAT_EQ(c.b, 1.0f);
}

TEST(BlackbodyToRGB, HotRedDecreases)
{
    // Above 6600K the red channel falls below 1
    Vec3 c = BlackbodyToRGB(10000.f);
    EXPECT_LT(c.r, 1.0f);
}

TEST(BlackbodyToRGB, DaylightIsNearWhite)
{
    // ~6500K is close to D65 daylight; all three channels should be significant
    Vec3 c = BlackbodyToRGB(6500.f);
    EXPECT_GT(c.r, 0.9f);
    EXPECT_GT(c.g, 0.9f);
    EXPECT_GT(c.b, 0.9f);
}

TEST(BlackbodyToRGB, WarmColorIsReddish)
{
    // ~3000K (incandescent bulb): much more red than blue
    Vec3 c = BlackbodyToRGB(3000.f);
    EXPECT_GT(c.r, c.b + 0.3f);
}

TEST(BlackbodyToRGB, CoolColorIsReddish)
{
    // 1000K: very red, almost no green, zero blue
    Vec3 c = BlackbodyToRGB(1000.f);
    EXPECT_FLOAT_EQ(c.r, 1.0f);
    EXPECT_LT(c.g, 0.3f);
    EXPECT_FLOAT_EQ(c.b, 0.0f);
}

TEST(BlackbodyToRGB, VeryHotColorIsBluish)
{
    // 40000K: blue = 1, red should be meaningfully reduced
    Vec3 c = BlackbodyToRGB(40000.f);
    EXPECT_FLOAT_EQ(c.b, 1.0f);
    EXPECT_LT(c.r, 0.8f);
}

// Verify the formula at a known interior point: 3200K (t=32, below-66 branch).
// Red = 1, Green = (99.47*ln(32) - 161.12) / 255, Blue = (138.52*ln(22) - 305.04) / 255
TEST(BlackbodyToRGB, KnownInteriorPoint3200K)
{
    float t = 32.f;
    float expectedG = (99.4708025861f * std::log(t) - 161.1195681661f) / 255.f;
    float expectedB = (138.5177312231f * std::log(t - 10.f) - 305.0447927307f) / 255.f;
    expectedG = std::max(0.f, std::min(1.f, expectedG));
    expectedB = std::max(0.f, std::min(1.f, expectedB));

    Vec3 c = BlackbodyToRGB(3200.f);
    EXPECT_FLOAT_EQ(c.r, 1.0f);
    EXPECT_NEAR(c.g, expectedG, 1e-5f);
    EXPECT_NEAR(c.b, expectedB, 1e-5f);
}

// Verify high-temperature branch at 8000K (t=80, above-66).
TEST(BlackbodyToRGB, KnownInteriorPoint8000K)
{
    float t = 80.f;
    float expectedR = 329.698727446f * std::pow(t - 60.f, -0.1332047592f) / 255.f;
    float expectedG = 288.1221695283f * std::pow(t - 60.f, -0.0755148492f) / 255.f;
    expectedR = std::max(0.f, std::min(1.f, expectedR));
    expectedG = std::max(0.f, std::min(1.f, expectedG));

    Vec3 c = BlackbodyToRGB(8000.f);
    EXPECT_NEAR(c.r, expectedR, 1e-5f);
    EXPECT_NEAR(c.g, expectedG, 1e-5f);
    EXPECT_FLOAT_EQ(c.b, 1.0f);
}

} // namespace bhr

// B10G11R11 packing (cubemap sky files): decode with the format's own rule and compare.
#include "Utils/Half.h"
namespace {
float DecodeUFloat(uint32_t bits, int mantBits)
{
    const uint32_t e = bits >> mantBits, m = bits & ((1u << mantBits) - 1u);
    const float scale = static_cast<float>(1u << mantBits);
    if (e == 0u)  return std::ldexp(static_cast<float>(m) / scale, -14);
    if (e == 31u) return m ? std::nanf("") : INFINITY;
    return std::ldexp(1.0f + static_cast<float>(m) / scale, static_cast<int>(e) - 15);
}
} // namespace

TEST(Half, PackB10G11R11RoundTripsWithinItsPrecision)
{
    // Upper bound: the half conversion rounds to nearest (up to half an ulp, 5e-4, high)
    // before the low mantissa bits are cut.
    const float vals[] = {0.0f, 1e-3f, 0.18f, 0.5f, 1.0f, 1.7f, 12.5f, 900.0f, 60000.0f};
    for (float r : vals)
        for (float g : vals)
        {
            const float b = 0.37f * r + 0.11f * g + 0.02f;
            const uint32_t p = bhr::geo::PackB10G11R11(r, g, b);
            const float dr = DecodeUFloat(p & 0x7FFu, 6), dg = DecodeUFloat((p >> 11) & 0x7FFu, 6), db = DecodeUFloat(p >> 22, 5);
            EXPECT_LE(dr, r * 1.0006f); EXPECT_GE(dr, r * (1.0f - 1.0f / 64.0f) - 1e-7f);
            EXPECT_LE(dg, g * 1.0006f); EXPECT_GE(dg, g * (1.0f - 1.0f / 64.0f) - 1e-7f);
            EXPECT_LE(db, b * 1.0006f); EXPECT_GE(db, b * (1.0f - 1.0f / 32.0f) - 1e-7f);
        }
    // No sign and no NaN: both become black.
    EXPECT_EQ(bhr::geo::PackB10G11R11(-1.0f, std::nanf(""), -0.0f), 0u);
}
