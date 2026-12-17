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

constexpr int kPinFull = kVrTopLevel + 1;           // pinnedLevel: hold the full size

float MinBudget(const VrGovernor& g)
{
    const float s = kVrLevels[g.level];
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

// A pinned level holds the eye size whatever the load: headroom fills in the density,
// overload thins it, and the budget does not wind up past what the size can use.
TEST(VrGovernor, APinnedLevelStaysAndTheDensityFollowsTheLoad)
{
    VrGovernor g;                                   // 45 fps target: 22.2 ms
    g.pinnedLevel = 1;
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
    EXPECT_FLOAT_EQ(g.resScale, kVrLevels[0]);
    EXPECT_FLOAT_EQ(g.density, 1.0f);
    EXPECT_FLOAT_EQ(g.budget, kVrLevels[0] * kVrLevels[0]);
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
    g.pinnedLevel = kPinFull;
    g.level = kVrTopLevel;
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
    g.pinnedLevel = kPinFull;
    g.level = kVrTopLevel;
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
    g.pinnedLevel = kPinFull;
    g.level = kVrTopLevel;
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
    g.pinnedLevel = kPinFull;
    g.level = kVrTopLevel;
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
    EXPECT_FLOAT_EQ(g.resScale, kVrLevels[g.level]);
    EXPECT_GE(g.density, std::clamp(g.minDensity, kFloorDensity, 1.0f));
}

TEST(VrGovernor, APinnedBudgetHoldsWithinTheFloors)
{
    VrGovernor g;
    g.pinnedLevel = kPinFull;
    g.level = kVrTopLevel;
    VrFrameCost c = Wall(200.0f);
    c.pinnedBudget = 0.9;
    (void)StepGovernor(g, c, kEye);
    EXPECT_FLOAT_EQ(g.budget, 0.9f);
    c.pinnedBudget = 0.0;
    (void)StepGovernor(g, c, kEye);
    EXPECT_FLOAT_EQ(g.budget, MinBudget(g));
}

namespace {

// A frame whose cost follows the work: a fixed part per eye area plus the traced rays.
float ModelMs(const VrGovernor& g, float perArea, float perRay)
{
    const float area = g.resScale * g.resScale;
    return perArea * area + perRay * area * g.density;
}

// Run `seconds` of GPU-timed frames of the model at 45 fps spacing; counts the level switches.
int RunModel(VrGovernor& g, float seconds, float perArea, float perRay)
{
    int switches = 0;
    for (float t = 0.0f; t < seconds; t += 1.0f / 45.0f)
    {
        VrFrameCost c = Wall(1000.0f / 45.0f);
        c.timed = true;
        c.gpuMs = ModelMs(g, perArea, perRay);
        const int before = g.level;
        (void)StepGovernor(g, c, kEye);
        switches += g.level != before;
    }
    return switches;
}

} // namespace

TEST(VrGovernor, LevelSizesAreEvenFractionsOfTheEye)
{
    for (int level = 0; level <= kVrTopLevel; ++level)
    {
        const VrEyeSize s = VrLevelSize(level, {2016, 2240});
        EXPECT_EQ(s.width % 2, 0u);
        EXPECT_EQ(s.height % 2, 0u);
        EXPECT_NEAR(s.width, 2016.0f * kVrLevels[level], 2.0f);
        EXPECT_NEAR(s.height, 2240.0f * kVrLevels[level], 2.0f);
    }
    EXPECT_EQ(VrLevelSize(kVrTopLevel, {2016, 2240}).width, 2016u);
    EXPECT_EQ(VrLevelSize(-3, {2016, 2240}).width, VrLevelSize(0, {2016, 2240}).width);
}

TEST(VrGovernor, LightLoadClimbsOneLevelAtATimeToTheTop)
{
    VrGovernor g;
    EXPECT_EQ(RunModel(g, kVrUpHeldS * 0.5f, 2.0f, 2.0f), 0);      // the dwell time comes first
    EXPECT_EQ(g.level, 0);
    EXPECT_EQ(RunModel(g, 40.0f, 2.0f, 2.0f), kVrTopLevel);
    EXPECT_EQ(g.level, kVrTopLevel);
}

TEST(VrGovernor, HeavyLoadStepsDownOnceTheDensityIsSpent)
{
    VrGovernor g;
    g.level = kVrTopLevel;
    g.budget = 1.0f;
    g.sinceSwitchS = 100.0f;
    // At full size even half the rays cost 40 ms (target 20 ms); at 0.6 it fits.
    RunModel(g, 30.0f, 20.0f, 40.0f);
    EXPECT_EQ(g.level, 0);
    EXPECT_GE(g.density, g.minDensity);
}

// A load that fits one level with dense rays and the next only barely: the governor picks a
// level and stays there.
TEST(VrGovernor, ASteadyLoadDoesNotFlapBetweenLevels)
{
    for (float perArea : {4.0f, 10.0f, 16.0f, 24.0f, 30.0f})
        for (float perRay : {8.0f, 20.0f, 40.0f})
        {
            VrGovernor g;
            RunModel(g, 60.0f, perArea, perRay);                     // settle
            EXPECT_EQ(RunModel(g, 120.0f, perArea, perRay), 0)
                << "per area " << perArea << " ms, per ray " << perRay << " ms, level " << g.level;
        }
}

TEST(VrGovernor, AStepUpThatDoesNotLastWaitsLongerNextTime)
{
    VrGovernor g;
    RunModel(g, 10.0f, 2.0f, 2.0f);                                  // cheap: climbs
    ASSERT_GT(g.level, 0);
    RunModel(g, 8.0f, 60.0f, 40.0f);                                 // the scene turns heavy
    EXPECT_EQ(g.level, 0);
    EXPECT_GT(g.upNeededS, kVrUpHeldS);
}

TEST(VrGovernor, APinAppliesAtOnceAndAutoResumes)
{
    VrGovernor g;
    g.pinnedLevel = kPinFull;
    (void)StepGovernor(g, Wall(10.0f), kEye);
    EXPECT_EQ(g.level, kVrTopLevel);
    g.pinnedLevel = 2;
    const auto size = StepGovernor(g, Wall(200.0f), kEye);
    ASSERT_TRUE(size.has_value());
    EXPECT_EQ(g.level, 1);
    EXPECT_EQ(size->width, VrLevelSize(1, kEye).width);
    g.pinnedLevel = 0;
    RunModel(g, 30.0f, 100.0f, 100.0f);
    EXPECT_EQ(g.level, 0);
}

// vr.targetFps is stored only after the user moved the slider (chosenFps); otherwise the aim
// follows the headset, so a desktop session no longer freezes it at 45.
TEST(VrGovernor, TargetFpsIsDerivedUntilTheUserChoosesOne)
{
    using bhr::VrTargetFps;
    EXPECT_FLOAT_EQ(VrTargetFps(0.0f, 90.0f), 45.0f);
    EXPECT_FLOAT_EQ(VrTargetFps(0.0f, 120.0f), 60.0f);
    EXPECT_FLOAT_EQ(VrTargetFps(0.0f, 144.0f), 72.0f);
    EXPECT_FLOAT_EQ(VrTargetFps(0.0f, 50.0f), 30.0f);       // floor 30
    EXPECT_FLOAT_EQ(VrTargetFps(0.0f, 0.0f), 45.0f);        // no rate reported
    EXPECT_FLOAT_EQ(VrTargetFps(80.0f, 144.0f), 80.0f);     // a choice beats the headset
    EXPECT_FLOAT_EQ(VrTargetFps(10.0f, 90.0f), bhr::kVrMinFps);
    EXPECT_FLOAT_EQ(bhr::VrGovernor{}.chosenFps, 0.0f);     // nothing chosen by default
}
