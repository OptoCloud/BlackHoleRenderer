// The tile renderer's unit-cost sanity (BlackHole/UnitCosts.h).

#include <gtest/gtest.h>

#include "BlackHole/UnitCosts.h"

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
