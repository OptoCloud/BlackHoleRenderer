// Universe/LevelSelect.h: the starfield's thresholds, monotone in distance, hysteresis, aberration.

#include "Universe/LevelSelect.h"
#include "BlackHole/BlackHoleParams.h"

#include <gtest/gtest.h>

#include <cmath>
#include <vector>

using namespace bhr::universe;

namespace {

// A sun-like star (radius in pc) seen through a footprint of 1e-3 rad.
LevelInput Sun(double distPc)
{
    return LevelInput{.radius = 2.25e-8, .distance = distPc, .footprint = 1e-3, .discRadiance = 600.0};
}

} // namespace

TEST(UniverseLevelSelect, SharesTheStarfieldVisibility)
{
    EXPECT_EQ(static_cast<float>(kLevelVisibleRadiance), bhr::BlackHoleParams::kStarVisibleRadiance);   // a float there
}

// The boundaries sit where SfAddStar and the visibility cut put them.
TEST(UniverseLevelSelect, Thresholds)
{
    const double r = 1.0, p = 1e-3;
    const auto at = [&](double d) { return SelectLevel({.radius = r, .distance = d, .footprint = p}); };
    EXPECT_EQ(at(r / p / kLevelDiscFull * 0.999), Level::Surface);
    EXPECT_EQ(at(r / p / kLevelDiscFull * 1.001), Level::Disc);
    EXPECT_EQ(at(r / p / kLevelDiscStart * 0.999), Level::Disc);
    EXPECT_EQ(at(r / p / kLevelDiscStart * 1.001), Level::Point);
    EXPECT_EQ(at(1e30), Level::Point);          // no brightness given: a point however far

    // Brightness: peak 0.4 B (r/d)^2 / p^2 = eps at d = r sqrt(0.4 B / eps) / p.
    LevelInput s = Sun(1.0);
    const double dVis = s.radius * std::sqrt(kLevelPointPeak * s.discRadiance / s.visibleRadiance) / s.footprint;
    s.distance = dVis * 0.999;
    EXPECT_EQ(SelectLevel(s), Level::Point);
    s.distance = dVis * 1.001;
    EXPECT_EQ(SelectLevel(s), Level::Glow);
}

TEST(UniverseLevelSelect, CulledBeyondReach)
{
    LevelInput s = Sun(1e12);
    EXPECT_EQ(SelectLevel(s), Level::Glow);     // unbounded reach: still part of the glow
    s.reach = 30.0;
    EXPECT_EQ(SelectLevel(s), Level::Culled);
    s.distance = 29.0;
    EXPECT_NE(SelectLevel(s), Level::Culled);
    // Even a huge nearby body is culled once past the reach.
    EXPECT_EQ(SelectLevel({.radius = 1e9, .distance = 1e40, .footprint = 1e-3, .reach = 1e39}), Level::Culled);
}

// Farther never means finer: fresh, and carrying the level from the step before.
TEST(UniverseLevelSelect, MonotoneWithDistance)
{
    for (const double reach : {1e6, std::numeric_limits<double>::infinity()})
    {
        Level prev = Level::Surface, fresh = Level::Surface;
        for (double d = 1e-12; d < 1e12; d *= 1.01)
        {
            LevelInput s = Sun(d);
            s.reach = reach;
            const Level carried = SelectLevel(s, prev);
            const Level now = SelectLevel(s);
            ASSERT_LE(carried, prev) << d;
            ASSERT_LE(now, fresh) << d;
            prev = carried;
            fresh = now;
        }
        EXPECT_EQ(fresh, reach < 1e300 ? Level::Culled : Level::Glow);
    }
}

// Within 5 % past a boundary the previous level holds; beyond it, it does not.
TEST(UniverseLevelSelect, HysteresisBand)
{
    const double dDisc = 1.0 / 1e-3;   // r / p for r = 1, p = 1e-3
    const auto at = [](double d, Level prev) { return SelectLevel({.radius = 1.0, .distance = d, .footprint = 1e-3}, prev); };
    EXPECT_EQ(at(dDisc * 1.03, Level::Point), Level::Point);
    EXPECT_EQ(at(dDisc * 1.03, Level::Disc), Level::Disc);       // held
    EXPECT_EQ(at(dDisc * 1.06, Level::Disc), Level::Point);      // past the band
    EXPECT_EQ(at(dDisc * 0.99, Level::Point), Level::Disc);      // up at the threshold itself

    // A camera jittering 2 % around the boundary changes level at most once.
    Level prev = Level::Point;
    int changes = 0;
    for (int i = 0; i < 200; ++i)
    {
        const Level l = at(dDisc * (1.0 + 0.02 * std::sin(0.7 * i)), prev);
        changes += (l != prev);
        prev = l;
    }
    EXPECT_LE(changes, 1);

    // The reach and the brightness boundaries have the same band.
    LevelInput s = Sun(31.0);
    s.reach = 30.0;
    EXPECT_EQ(SelectLevel(s, Level::Culled), Level::Culled);
    EXPECT_EQ(SelectLevel(s, Level::Glow), Level::Glow);         // a sun at 31 pc is glow
}

// Compression c is the same as being c times farther (for everything but the reach), and more
// compression never gives a finer level.
TEST(UniverseLevelSelect, AberrationShiftsConsistently)
{
    for (double d = 1e-9; d < 1e6; d *= 1.7)
    {
        Level last = Level::Surface;
        for (const double c : {1.0, 1.5, 3.0, 10.0, 1e3})
        {
            LevelInput s = Sun(d);
            s.compression = c;
            const Level l = SelectLevel(s);
            ASSERT_EQ(l, SelectLevel(Sun(d * c))) << d << " " << c;
            ASSERT_LE(l, last);
            last = l;
        }
    }
    // A compression below 1 is treated as 1 (no magnification here).
    LevelInput s = Sun(1e-6);
    s.compression = 0.1;
    EXPECT_EQ(SelectLevel(s), SelectLevel(Sun(1e-6)));
}

// A resolved body keeps its disc however dim (it still hides the sky behind it).
TEST(UniverseLevelSelect, DimResolvedBodyIsNotGlow)
{
    EXPECT_EQ(SelectLevel({.radius = 1.0, .distance = 800.0, .footprint = 1e-3, .discRadiance = 1e-12}), Level::Disc);
    EXPECT_EQ(SelectLevel({.radius = 1.0, .distance = 100.0, .footprint = 1e-3, .discRadiance = 1e-12}), Level::Surface);
    EXPECT_EQ(SelectLevel({.radius = 1.0, .distance = 0.0, .footprint = 1e-3}), Level::Surface);   // inside it
}
