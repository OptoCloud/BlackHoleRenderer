// VR frame-rate governor (App/State/VrGovernor.h): how the budget answers to fast frames,
// late frames, frames below the floor and lone stalls, and the eye size it hands back.
// Expected values follow from the rules in StepGovernor (cut 0.7 / 0.5 below the floor,
// (target / cost)^0.75 on sustained load, +3 % with clear headroom).

#include "App/State/VrGovernor.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>

using namespace bhr;

namespace {

constexpr VrEyeSize kEye{2000, 2200};

VrFrameCost Wall(float ms)
{
    VrFrameCost c;
    c.wallMs = ms;
    return c;
}

float MinBudget(const VrGovernor& g)
{
    const float s = std::clamp(g.scale, kFloorResScale, 1.0f);
    const float d = std::clamp(g.minDensity, kFloorDensity, 1.0f);
    return s * s * d;
}

} // namespace

TEST(VrGovernor, NoElapsedTimeChangesNothing)
{
    VrGovernor g;
    const VrGovernor before = g;
    EXPECT_FALSE(StepGovernor(g, Wall(0.0f), kEye).has_value());
    EXPECT_EQ(g.budget, before.budget);
    EXPECT_EQ(g.wallMs, before.wallMs);
}

// The eye size is the user's scale and never follows the load: headroom fills in the density,
// overload thins it, and the budget does not wind up past what the size can use.
TEST(VrGovernor, TheEyeSizeStaysAndTheDensityFollowsTheLoad)
{
    VrGovernor g;                                   // 45 fps target: 22.2 ms
    g.budget = 0.2f;
    const auto first = StepGovernor(g, Wall(10.0f), kEye);
    ASSERT_TRUE(first.has_value());
    EXPECT_FLOAT_EQ(g.budget, 0.2f * 1.03f);
    for (int i = 0; i < 200; ++i)
    {
        const auto size = StepGovernor(g, Wall(10.0f), kEye);
        ASSERT_TRUE(size.has_value());
        EXPECT_EQ(size->width, first->width);
        EXPECT_EQ(size->height, first->height);
    }
    EXPECT_FLOAT_EQ(g.resScale, g.scale);
    EXPECT_FLOAT_EQ(g.density, 1.0f);
    EXPECT_FLOAT_EQ(g.budget, g.scale * g.scale);
    for (int i = 0; i < 20; ++i)
    {
        const auto size = StepGovernor(g, Wall(100.0f), kEye);
        ASSERT_TRUE(size.has_value());
        EXPECT_EQ(size->width, first->width);
    }
    EXPECT_FLOAT_EQ(g.density, g.minDensity);
}

TEST(VrGovernor, BelowTheFloorCutsAtOnceThenHarder)
{
    VrGovernor g;
    g.scale = 1.0f;
    g.minDensity = kFloorDensity;                   // room for both cuts
    g.budget = 0.8f;
    const float floorMs = 1000.0f / kVrMinFps;      // wall time: aim 1
    (void)StepGovernor(g, Wall(floorMs * 1.2f), kEye);
    EXPECT_FLOAT_EQ(g.budget, 0.8f * 0.7f);
    EXPECT_EQ(g.framesBelowFloor, 1);
    (void)StepGovernor(g, Wall(floorMs * 1.2f), kEye);
    EXPECT_FLOAT_EQ(g.budget, 0.8f * 0.7f * 0.5f);
    EXPECT_EQ(g.framesBelowFloor, 2);
    EXPECT_FLOAT_EQ(g.ceiling, g.budget);
}

TEST(VrGovernor, OneLateFrameIsNoiseTwoAreLoad)
{
    VrGovernor g;
    g.scale = 1.0f;
    g.budget = 0.8f;
    const float targetMs = 1000.0f / g.targetFps;
    const float late = targetMs * 1.3f;             // above target, below the floor
    (void)StepGovernor(g, Wall(late), kEye);
    EXPECT_FLOAT_EQ(g.budget, 0.8f);
    (void)StepGovernor(g, Wall(late), kEye);
    const float cut = std::clamp(std::pow(targetMs / late, 0.75f), 0.6f, 1.0f);
    EXPECT_NEAR(g.budget, 0.8f * cut, 1e-6f);
    EXPECT_EQ(g.framesBelowFloor, 0);
}

TEST(VrGovernor, ALoneStallIsIgnoredAPersistentOneIsNot)
{
    VrGovernor g;
    g.scale = 1.0f;
    g.budget = 0.8f;
    EXPECT_FALSE(StepGovernor(g, Wall(400.0f), kEye).has_value());
    EXPECT_FALSE(StepGovernor(g, Wall(400.0f), kEye).has_value());
    EXPECT_FLOAT_EQ(g.budget, 0.8f);
    EXPECT_TRUE(StepGovernor(g, Wall(400.0f), kEye).has_value());   // the third in a row counts
    EXPECT_LT(g.budget, 0.8f);
    (void)StepGovernor(g, Wall(10.0f), kEye);
    EXPECT_EQ(g.hitchFrames, 0);
}

TEST(VrGovernor, TimedCostIsGpuPlusCpuAgainstATenthLowerAim)
{
    VrGovernor g;
    g.scale = 1.0f;
    g.budget = 0.5f;
    g.cpuMs = 2.0f;
    const float targetMs = 0.9f * 1000.0f / g.targetFps;
    VrFrameCost c = Wall(1000.0f / 30.0f);          // the compositor's interval says "late"
    c.timed = true;
    c.gpuMs = targetMs * 0.5f - g.cpuMs;            // the frame itself is cheap
    (void)StepGovernor(g, c, kEye);
    EXPECT_TRUE(g.costTimed);
    EXPECT_FLOAT_EQ(g.gpuMs, c.gpuMs);
    EXPECT_FLOAT_EQ(g.budget, 0.5f * 1.03f);        // headroom, not an overrun
}

TEST(VrGovernor, FloorsHoldAndTheEyeSizeIsEvenAndBounded)
{
    VrGovernor g;
    for (int i = 0; i < 50; ++i)
        (void)StepGovernor(g, Wall(200.0f), kEye);  // far below the floor, every frame
    EXPECT_FLOAT_EQ(g.budget, MinBudget(g));
    const auto size = StepGovernor(g, Wall(200.0f), kEye);
    ASSERT_TRUE(size.has_value());
    EXPECT_EQ(size->width % 2, 0u);
    EXPECT_EQ(size->height % 2, 0u);
    EXPECT_GE(size->width, 64u);
    EXPECT_LE(size->width, kEye.width);
    EXPECT_FLOAT_EQ(g.resScale, std::clamp(g.scale, kFloorResScale, 1.0f));
    EXPECT_GE(g.density, std::clamp(g.minDensity, kFloorDensity, 1.0f));

}

TEST(VrGovernor, APinnedBudgetHoldsWithinTheFloors)
{
    VrGovernor g;
    g.scale = 1.0f;
    VrFrameCost c = Wall(200.0f);
    c.pinnedBudget = 0.9;
    (void)StepGovernor(g, c, kEye);
    EXPECT_FLOAT_EQ(g.budget, 0.9f);
    c.pinnedBudget = 0.0;
    (void)StepGovernor(g, c, kEye);
    EXPECT_FLOAT_EQ(g.budget, MinBudget(g));
}
