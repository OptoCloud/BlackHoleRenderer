// The VR ray-density falloff (Shaders/Progressive/Foveation.hlsli), the function GenerateSamples
// compiles: full inside the inner angle, the edge value past the falloff, smooth and monotonic
// between, never below what the preview's fill-in covers.

#include "Progressive/Foveation.hlsli"

#include <gtest/gtest.h>

using namespace bhr;

TEST(Foveation, FullInsideEdgeOutsideHalfwayInTheMiddle)
{
    EXPECT_EQ(FoveationFactor(0.0f, 20.0f, 30.0f, 0.25f), 1.0f);
    EXPECT_EQ(FoveationFactor(20.0f, 20.0f, 30.0f, 0.25f), 1.0f);
    EXPECT_FLOAT_EQ(FoveationFactor(35.0f, 20.0f, 30.0f, 0.25f), 0.625f);   // smoothstep(1/2) = 1/2
    EXPECT_FLOAT_EQ(FoveationFactor(50.0f, 20.0f, 30.0f, 0.25f), 0.25f);
    EXPECT_FLOAT_EQ(FoveationFactor(89.0f, 20.0f, 30.0f, 0.25f), 0.25f);
}

TEST(Foveation, FallsMonotonically)
{
    float last = 1.0f;
    for (float a = 0.0f; a <= 90.0f; a += 0.5f)
    {
        const float f = FoveationFactor(a, 15.0f, 25.0f, 0.1f);
        EXPECT_LE(f, last) << a;
        EXPECT_GE(f, 0.1f * (1.0f - 1e-6f)) << a;
        last = f;
    }
}

TEST(Foveation, ZeroWidthIsAStepAndEdgeOneIsOff)
{
    EXPECT_EQ(FoveationFactor(9.9f, 10.0f, 0.0f, 0.5f), 1.0f);
    EXPECT_FLOAT_EQ(FoveationFactor(10.1f, 10.0f, 0.0f, 0.5f), 0.5f);
    EXPECT_EQ(FoveationFactor(80.0f, 10.0f, 20.0f, 1.0f), 1.0f);
}

TEST(Foveation, TheDensityKeepsAFloorButNeverRises)
{
    EXPECT_FLOAT_EQ(FoveatedDensity(0.8f, 0.25f), 0.2f);
    EXPECT_FLOAT_EQ(FoveatedDensity(0.1f, 0.05f), 0.03125f);
    EXPECT_FLOAT_EQ(FoveatedDensity(0.02f, 0.5f), 0.02f);                   // already below the floor
}

TEST(Foveation, AutomaticFarFieldToleranceLoosensOffCentreToAtMostFourTimes)
{
    EXPECT_FLOAT_EQ(FoveatedTolerance(1.0e-3f, 1.0f), 1.0e-3f);
    EXPECT_FLOAT_EQ(FoveatedTolerance(1.0e-3f, 0.5f), 2.0e-3f);
    EXPECT_FLOAT_EQ(FoveatedTolerance(1.0e-3f, 0.05f), 4.0e-3f);
}
