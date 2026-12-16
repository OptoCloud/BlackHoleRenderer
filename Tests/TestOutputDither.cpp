// TestOutputDither.cpp - the output dither on the CPU: the noise of Post/PostDither.hlsli
// (through PostProcessCore/OutputDither.h) and the dithered 8-bit PNG conversion of
// Assets/ImageWriter (PostProcessor --png). The GPU display pass runs the same source and
// is checked against this twin in TestGpuPost.cpp (GpuPost.Dither*).

#include <gtest/gtest.h>

#include "Assets/ImageWriter.h"
#include "PostProcessCore/OutputDither.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

using namespace bhr;

namespace {

// TPDF on (-1, 1): mean 0, variance 1/6, symmetric; samples of the hash are independent
// enough that the sample moments stay within 5 standard errors (N = 3 x 2^18).
TEST(OutputDither, NoiseIsTriangularAndCentred)
{
    double sum = 0.0, sum2 = 0.0, lo = 0.0, hi = 0.0;
    size_t inner = 0, n = 0;
    for (uint32_t y = 0; y < 512; ++y)
        for (uint32_t x = 0; x < 512; ++x)
            for (uint32_t c = 0; c < 3; ++c)
            {
                const double v = post::DitherTpdf(x, y, c, 17u);
                sum += v;
                sum2 += v * v;
                lo = std::min(lo, v);
                hi = std::max(hi, v);
                inner += std::fabs(v) < 0.5;   // P(|v| < 1/2) = 3/4 for the triangle
                ++n;
            }
    const double mean = sum / n, var = sum2 / n - mean * mean;
    const double seMean = std::sqrt(1.0 / 6.0 / n);
    const double seVar  = std::sqrt((1.0 / 15.0 - 1.0 / 36.0) / n);   // E[v^4] = 1/15
    const double seIn   = std::sqrt(0.75 * 0.25 / n);
    EXPECT_GT(lo, -1.0);
    EXPECT_LT(hi, 1.0);
    EXPECT_LE(std::fabs(mean), 5.0 * seMean);
    EXPECT_LE(std::fabs(var - 1.0 / 6.0), 5.0 * seVar);
    EXPECT_LE(std::fabs(static_cast<double>(inner) / n - 0.75), 5.0 * seIn);
    // Deterministic per (pixel, channel, seed); another seed or channel is another value.
    EXPECT_EQ(post::DitherTpdf(3, 4, 0, 17u), post::DitherTpdf(3, 4, 0, 17u));
    EXPECT_NE(post::DitherTpdf(3, 4, 0, 17u), post::DitherTpdf(3, 4, 0, 18u));
    EXPECT_NE(post::DitherTpdf(3, 4, 0, 17u), post::DitherTpdf(3, 4, 1, 17u));
}

// The sRGB pair is an inverse pair on the codes (what the display pass relies on).
TEST(OutputDither, SrgbRoundTripsTheCodes)
{
    for (int k = 0; k < 256; ++k)
    {
        const float e = post::DitherSrgbEncode(post::DitherSrgbDecode(k / 255.0f));
        EXPECT_NEAR(e * 255.0f, static_cast<float>(k), 1e-3f) << k;
    }
}

std::vector<geo::Half4> Ramp(int w, int h, float lo, float hi)
{
    std::vector<geo::Half4> img(static_cast<size_t>(w) * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            const float v = lo + (hi - lo) * x / (w - 1);
            img[static_cast<size_t>(y) * w + x] = geo::ToHalf4(Vec3(v), 1.0f);
        }
    return img;
}

// Strength 0 (BHR_DITHER=0) is the old conversion bit for bit: clamp, x 255, + 0.5, truncate.
TEST(OutputDither, PngStrengthZeroIsTheOldRounding)
{
    const std::vector<geo::Half4> img = Ramp(997, 3, -0.1f, 1.1f);
    const std::vector<uint8_t> a = Half4ToRgb8(img.data(), img.size());
    const std::vector<uint8_t> b = Half4ToRgb8(img.data(), img.size(), 997, PngDither{.strength = 0.0f, .seed = 5u});
    ASSERT_EQ(a, b);
    for (size_t i = 0; i < img.size(); ++i)
    {
        const float v = std::clamp(geo::HalfBitsToFloat(img[i].x), 0.0f, 1.0f);
        ASSERT_EQ(a[i * 3], static_cast<uint8_t>(v * 255.0f + 0.5f));
    }
}

// A dark encoded ramp (codes 2 to 12 over 1024 px) to 8 bits with the dither: within 1.5 LSB
// (noise below 1 plus the rounding), unbiased (mean error within 4 x 0.5 / sqrt(N), the TPDF
// total error having a standard deviation of 0.5 LSB), and the ~100 px steps break up.
// Strictly the bound on N is for independent samples; the hash makes them so.
TEST(OutputDither, PngDitherIsUnbiasedAndBreaksBanding)
{
    const int w = 1024, h = 32;
    const std::vector<geo::Half4> img = Ramp(w, h, 2.0f / 255.0f, 12.0f / 255.0f);
    const std::vector<uint8_t> plain = Half4ToRgb8(img.data(), img.size());
    const std::vector<uint8_t> dith  = Half4ToRgb8(img.data(), img.size(), w, PngDither{.strength = 1.0f, .seed = 3u});
    double sum = 0.0, worst = 0.0;
    int runsPlain = 0, runsDith = 0;
    for (int y = 0; y < h; ++y)
    {
        ++runsPlain;
        ++runsDith;
        for (int x = 0; x < w; ++x)
        {
            const size_t i = static_cast<size_t>(y) * w + x;
            for (int c = 0; c < 3; ++c)
            {
                const double target = 255.0 * geo::HalfBitsToFloat((&img[i].x)[c]);
                const double err = dith[i * 3 + c] - target;
                sum += err;
                worst = std::max(worst, std::fabs(err));
            }
            if (x > 0)
            {
                runsPlain += plain[i * 3] != plain[(i - 1) * 3];
                runsDith  += dith[i * 3] != dith[(i - 1) * 3];
            }
        }
    }
    const double n = 3.0 * w * h;
    EXPECT_LE(worst, 1.5 + 1e-4);
    EXPECT_LE(std::fabs(sum / n), 4.0 * 0.5 / std::sqrt(n));
    // Mean run of one code along a row: ~100 px plain; with the dither at most
    // 1 / (1 - 0.59375) px (neighbours share a code with probability <= 9/16 + 2/64).
    const double meanPlain = static_cast<double>(w) * h / runsPlain, meanDith = static_cast<double>(w) * h / runsDith;
    EXPECT_GE(meanPlain, 80.0);
    EXPECT_LE(meanDith, 1.0 / (1.0 - 0.59375));
    // Deterministic for a seed.
    EXPECT_EQ(dith, Half4ToRgb8(img.data(), img.size(), w, PngDither{.strength = 1.0f, .seed = 3u}));
}

} // namespace
