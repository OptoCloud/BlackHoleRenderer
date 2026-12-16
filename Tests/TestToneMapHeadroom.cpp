// TestToneMapHeadroom.cpp - the tone map operators for a display with headroom h = peak /
// paper white (Post/PostTonemap.hlsli, ApplyTonemap with a headroom), against closed forms:
//   - h <= 1 (an SDR display, or the field never set) is the plain operator, bit for bit;
//   - Reinhard is x / (1 + x / h) exactly (slope 1 at 0, asymptote h);
//   - ACES and AgX are the plain operator up to their own shoulder, never below it, and rise
//     to the Reinhard-to-h curve above it (the larger of the two);
//   - None is not changed;
//   - the value reaches the per-pixel composite through PostProcessSettings::displayHeadroom
//     and MakePostParams.
// Exact comparisons are on identical float expressions; the closed forms are in double with
// the fp32 rounding of one divide (a few ulp) as tolerance.

#include <gtest/gtest.h>

#include "PostProcessCore/PostFrameBuilders.h"
#include "PostProcessCore/PostKernels.h"

#include <cmath>
#include <cstring>

using namespace bhr;
using namespace bhr::post;

namespace {

constexpr TonemapOperator kOps[] = {TonemapOperator::None, TonemapOperator::Reinhard, TonemapOperator::ACES,
                                    TonemapOperator::AgX};
constexpr float kXs[] = {0.0f, 0.001f, 0.05f, 0.18f, 0.5f, 1.0f, 2.0f, 8.0f, 64.0f, 4096.0f};

} // namespace

TEST(ToneMapHeadroom, SdrDisplayIsThePlainOperatorBitForBit)
{
    for (const TonemapOperator op : kOps)
        for (const float x : kXs)
            for (const float h : {1.0f, 0.5f, 0.0f})
            {
                const Vec3 want = ApplyTonemap(Vec3(x, 0.5f * x, 2.0f * x), op);
                const Vec3 got  = ApplyTonemap(Vec3(x, 0.5f * x, 2.0f * x), op, h);
                EXPECT_EQ(std::memcmp(&want, &got, sizeof want), 0) << "op " << static_cast<int>(op) << " x " << x << " h " << h;
            }
}

TEST(ToneMapHeadroom, ReinhardIsXOverOnePlusXOverH)
{
    for (const float h : {1.5f, 4.0f, 12.5f})
        for (const float x : kXs)
        {
            const double want = static_cast<double>(x) / (1.0 + static_cast<double>(x) / h);
            const float  got  = ApplyTonemap(Vec3(x), TonemapOperator::Reinhard, h).y;
            EXPECT_NEAR(got, want, 4e-7 * want + 1e-9) << "h " << h << " x " << x;
        }
}

TEST(ToneMapHeadroom, AcesAndAgxKeepTheirLookAndRiseAboveTheirShoulder)
{
    const float h = 4.0f;
    for (const TonemapOperator op : {TonemapOperator::ACES, TonemapOperator::AgX})
    {
        float prev = -1.0f;
        for (float x = 0.0f; x < 1e5f; x = x * 1.05f + 1e-4f)
        {
            const float plain = ApplyTonemap(Vec3(x), op).y;
            const float got   = ApplyTonemap(Vec3(x), op, h).y;
            const float reinh = static_cast<float>(x / (1.0 + static_cast<double>(x) / h));
            EXPECT_GE(got, plain) << "x " << x;                                  // never darker than the SDR look
            EXPECT_GE(got, prev - 1e-6f) << "x " << x;                           // monotonic
            EXPECT_LE(got, std::max(plain, reinh) * (1.0f + 1e-6f)) << "x " << x; // exactly the larger of the two
            prev = got;
        }
        // Mid-grey is untouched; the far highlight reaches the peak instead of clipping at 1.
        EXPECT_EQ(ApplyTonemap(Vec3(0.18f), op, h).y, ApplyTonemap(Vec3(0.18f), op).y);
        EXPECT_GT(ApplyTonemap(Vec3(64.0f), op, h).y, 3.5f);
        EXPECT_NEAR(ApplyTonemap(Vec3(1e9f), op, h).y, h, 1e-5f * h);
    }
}

TEST(ToneMapHeadroom, NoneIsNotChanged)
{
    for (const float x : kXs)
        EXPECT_EQ(ApplyTonemap(Vec3(x), TonemapOperator::None, 4.0f).y, x);
}

TEST(ToneMapHeadroom, SettingsReachThePerPixelComposite)
{
    PostProcessSettings s;
    s.tonemap = TonemapOperator::Reinhard;
    EXPECT_EQ(MakePostParams(s).displayHeadroom, 1.0f);   // the default is an SDR display
    s.displayHeadroom = 5.0f;
    const PostParams p = MakePostParams(s);
    EXPECT_EQ(p.displayHeadroom, 5.0f);
    EXPECT_EQ(p.tonemap, static_cast<uint>(TonemapOperator::Reinhard));
}
