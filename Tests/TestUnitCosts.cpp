// The tile renderer's pure parts: the unit-cost sanity (BlackHole/UnitCosts.h) and when the
// full render composites again (Trace/FullTraceState.h).

#include <gtest/gtest.h>

#include "BlackHole/UnitCosts.h"
#include "Trace/FullTraceState.h"

using namespace bhr;

TEST(UnitCosts, ACostBelowTheCheaperClassIsRaisedToIt)
{
    // The stored entry that stalled renders: near 0.000128 ms against far 0.7 ms.
    double ms[3] = {0.6995722514285714, 0.000128, 0.0};
    MonotoneUnitCosts(ms, 3);
    EXPECT_DOUBLE_EQ(ms[0], 0.6995722514285714);
    EXPECT_DOUBLE_EQ(ms[1], 0.6995722514285714);
    EXPECT_DOUBLE_EQ(ms[2], 0.0);                 // unmeasured stays unmeasured
}

TEST(UnitCosts, ValidCostsAreUntouched)
{
    double ms[3] = {0.234, 1.256, 9.0};
    MonotoneUnitCosts(ms, 3);
    EXPECT_DOUBLE_EQ(ms[0], 0.234);
    EXPECT_DOUBLE_EQ(ms[1], 1.256);
    EXPECT_DOUBLE_EQ(ms[2], 9.0);
}

TEST(UnitCosts, UnmeasuredClassesAreSkippedNotTreatedAsCheap)
{
    double ms[3] = {0.0, 0.5, 0.2};               // far unmeasured: near is the first floor
    MonotoneUnitCosts(ms, 3);
    EXPECT_DOUBLE_EQ(ms[0], 0.0);
    EXPECT_DOUBLE_EQ(ms[1], 0.5);
    EXPECT_DOUBLE_EQ(ms[2], 0.5);
    double none[3] = {0.0, 0.0, 0.0};
    MonotoneUnitCosts(none, 3);
    EXPECT_EQ(none[0] + none[1] + none[2], 0.0);
}

TEST(UnitCosts, ARunawayFarCostStillRaisesTheOthers)
{
    double ms[3] = {2.0, 0.1, 0.1};
    MonotoneUnitCosts(ms, 3);
    EXPECT_DOUBLE_EQ(ms[1], 2.0);
    EXPECT_DOUBLE_EQ(ms[2], 2.0);
}

namespace {

CompositeKey CompositeKeyAt(uint32_t generation)
{
    CompositeKey k;
    k.outputGeneration = generation;
    k.w = 1920; k.h = 1080; k.maxSteps = 4096; k.ssaa = 4;
    k.exposureEV = 0.5f; k.bloom = 1.0f; k.influence = 50.0f;
    return k;
}

} // namespace

TEST(FullTraceState, FinishedTraceCompositesOnceThenIdles)
{
    CompositeCache c;
    EXPECT_TRUE(c.Needed(CompositeKeyAt(1), true));
    EXPECT_FALSE(c.Needed(CompositeKeyAt(1), true));
    CompositeKey brighter = CompositeKeyAt(1);
    brighter.exposureEV = 1.0f;
    EXPECT_TRUE(c.Needed(brighter, true));
}

TEST(FullTraceState, PartialTraceCompositesEveryFrame)
{
    CompositeCache c;
    EXPECT_TRUE(c.Needed(CompositeKeyAt(1), false));
    EXPECT_TRUE(c.Needed(CompositeKeyAt(1), false));
    EXPECT_TRUE(c.Needed(CompositeKeyAt(1), true));      // the frame the trace completes
    EXPECT_FALSE(c.Needed(CompositeKeyAt(1), true));
}

// A same-size swapchain recreation binds a new output image that may reuse the old handle;
// its contents are undefined, so the new binding (generation) must composite again.
TEST(FullTraceState, NewOutputBindingCompositesAgain)
{
    CompositeCache c;
    EXPECT_TRUE(c.Needed(CompositeKeyAt(1), true));
    EXPECT_FALSE(c.Needed(CompositeKeyAt(1), true));
    EXPECT_TRUE(c.Needed(CompositeKeyAt(2), true));
    EXPECT_FALSE(c.Needed(CompositeKeyAt(2), true));
}

TEST(FullTraceState, InvalidateForcesTheNextComposite)
{
    CompositeCache c;
    EXPECT_TRUE(c.Needed(CompositeKeyAt(1), true));
    c.Invalidate();
    EXPECT_TRUE(c.Needed(CompositeKeyAt(1), true));
}
