// The camera's tiered place (Universe/UniverseNav.h): placing, exact moves and the derived
// hole-relative position.

#include <gtest/gtest.h>

#include "Universe/UniverseNav.h"
#include "Universe/Units.h"

#include <cmath>
#include <limits>

using namespace bhr;
using universe::Tier;

namespace {

// A Sgr A*-sized hole (10^6.6 solar masses), mass 1: one world unit is one M.
double MetresPerUnit() { return units::MetresPerM(6.6); }

UniverseNav MakeNav()
{
    UniverseNav n;
    n.Configure(MetresPerUnit());
    return n;
}

} // namespace

TEST(UniverseNav, StartsInTheHostSystemAtTheHole)
{
    UniverseNav n = MakeNav();
    EXPECT_EQ(n.CurrentTier(), Tier::System);
    const DVec3 r = n.HoleRelative();
    EXPECT_NEAR(glm::length(r), 0.0, 1e-12);
}

TEST(UniverseNav, PlacingNearTheHoleIsExact)
{
    UniverseNav n = MakeNav();
    const DVec3 want(50.0, -3.25, 0.125);
    n.Place(want);
    EXPECT_EQ(n.CurrentTier(), Tier::System);
    const DVec3 got = n.HoleRelative();
    for (int i = 0; i < 3; ++i)
        EXPECT_NEAR(got[i], want[i], 1e-12) << i;
}

TEST(UniverseNav, PlacingFartherPicksTheGalaxyThenTheUniverseTier)
{
    UniverseNav n = MakeNav();
    // 1e6 M is 0.19 pc: past the 1000 AU (25000 M) system radius, well inside the galaxy.
    n.Place(DVec3(1.0e6, 0.0, 0.0));
    EXPECT_EQ(n.CurrentTier(), Tier::Galaxy);
    EXPECT_NEAR(n.HoleRelative().x, 1.0e6, 1e-3);          // the galaxy tier is good to ~1 km = 3e-7 M

    // 1.6e13 M is 3 Mpc: outside the 15 kpc galaxy.
    n.Place(DVec3(1.6e13, 0.0, 1.3e12));
    EXPECT_EQ(n.CurrentTier(), Tier::Universe);
    const DVec3 r = n.HoleRelative();
    EXPECT_NEAR(r.x, 1.6e13, 5.0e3);                       // 3400 km is 6e-4 M ... plus rounding in M
    EXPECT_NEAR(r.z, 1.3e12, 5.0e3);

    // Back into the system: exact again.
    n.Place(DVec3(10.0, 0.0, 0.0));
    EXPECT_EQ(n.CurrentTier(), Tier::System);
    EXPECT_NEAR(n.HoleRelative().x, 10.0, 1e-12);
}

TEST(UniverseNav, ManySmallMovesAddUpExactly)
{
    UniverseNav n = MakeNav();
    n.Place(DVec3(1.0e4, 0.0, 0.0));                        // 390 AU: the system tier
    ASSERT_EQ(n.CurrentTier(), Tier::System);
    for (int i = 0; i < 100000; ++i)
        n.Move(DVec3(0.0, 1.0e-3, 0.0));                    // 100000 steps of 1e-3 M = 100 M in all
    const DVec3 r = n.HoleRelative();
    EXPECT_NEAR(r.x, 1.0e4, 1e-9);
    EXPECT_NEAR(r.y, 100.0, 1e-7);
}

TEST(UniverseNav, FlyingOutLeavesTheTiersInOrderAndStaysContinuous)
{
    UniverseNav n = MakeNav();
    n.Place(DVec3(1.0e4, 0.0, 0.0));
    std::vector<Tier> seen{n.CurrentTier()};
    double x = 1.0e4;
    for (int i = 0; i < 400 && n.CurrentTier() != Tier::Universe; ++i)
    {
        const double step = 0.2 * x;                        // 20 % more distance each step
        n.Move(DVec3(step, 0.0, 0.0));
        x += step;
        if (n.CurrentTier() != seen.back())
            seen.push_back(n.CurrentTier());
        // The derived position follows the moves to within the tier's precision (1 M here is
        // far finer than any tier boundary matters).
        ASSERT_NEAR(n.HoleRelative().x, x, 1.0 + x * 1e-12) << "step " << i;
    }
    ASSERT_EQ(seen.size(), 3u);
    EXPECT_EQ(seen[0], Tier::System);
    EXPECT_EQ(seen[1], Tier::Galaxy);
    EXPECT_EQ(seen[2], Tier::Universe);
}

TEST(UniverseNav, TheHostStarIsTheSunInTheTiltedGalaxyFrame)
{
    UniverseNav n = MakeNav();
    const DVec3 host = universe::Sub(n.Host().pos, universe::CellPos{}, universe::kGalaxyGrid);
    EXPECT_NEAR(glm::length(host), std::sqrt(8200.0 * 8200.0 + 20.0 * 20.0), 1e-6);
    // The galactic centre lies in the shader's SkyCentre direction from the Sun, and the pole at
    // SkyPole (Shaders/FlatSpace/SkyModel.hlsli).
    const DVec3 toCentre = glm::normalize(-host);
    const DVec3 skyCentre(-0.906949, -0.322237, 0.271304);
    EXPECT_GT(glm::dot(toCentre, skyCentre), 0.9999);
    const DVec3 pole = n.GalaxyToTierMatrix() * DVec3(0.0, 0.0, 1.0);
    EXPECT_NEAR(pole.x, 0.119952, 1e-5);
    EXPECT_NEAR(pole.z, 0.899640, 1e-5);
}

TEST(UniverseNav, ChangingTheScaleKeepsTheCameraWhereItIsInWorldUnits)
{
    UniverseNav n = MakeNav();
    n.Place(DVec3(1.0e4, 5.0, -7.0));
    n.Configure(2.0 * MetresPerUnit());                     // a heavier hole: a world unit is longer
    const DVec3 r = n.HoleRelative();
    EXPECT_NEAR(r.x, 1.0e4, 1e-6);
    EXPECT_NEAR(r.y, 5.0, 1e-6);
    EXPECT_NEAR(r.z, -7.0, 1e-6);
}

TEST(UniverseNav, TheGalaxyPositionIsTheHostPlusTheOffset)
{
    UniverseNav n = MakeNav();
    // At the hole the camera is at the Sun's place: (8200, 0, 20) pc in the galaxy's model frame.
    DVec3 g = n.GalaxyModelPositionPc();
    EXPECT_NEAR(g.x, 8200.0, 1e-9);
    EXPECT_NEAR(g.y, 0.0, 1e-9);
    EXPECT_NEAR(g.z, 20.0, 1e-9);

    // One parsec along the world +x from the hole: the tier position moves by 1 pc along +x, and
    // the model-frame position by the same vector rotated into the galaxy's axes.
    const DVec3 before = n.GalaxyPositionPc();
    n.Place(DVec3(n.UnitsPerPc(), 0.0, 0.0));
    EXPECT_EQ(n.CurrentTier(), Tier::Galaxy);
    const DVec3 after = n.GalaxyPositionPc();
    EXPECT_NEAR(after.x - before.x, 1.0, 1e-9);
    EXPECT_NEAR(after.y - before.y, 0.0, 1e-9);
    EXPECT_NEAR(glm::length(n.GalaxyModelPositionPc() - g), 1.0, 1e-9);

    // 3 Mpc out, in the universe tier: from the galaxy's centre, to the tier's precision.
    n.Place(DVec3(3.0e6 * n.UnitsPerPc(), 0.0, 0.0));
    EXPECT_EQ(n.CurrentTier(), Tier::Universe);
    EXPECT_NEAR(n.GalaxyPositionPc().x, before.x + 3.0e6, 100.0);
}

// A non-finite position (a broken flight state) is ignored by Place and Move: the tracker keeps
// its last good place.
TEST(UniverseNav, NonFinitePlacesAndMovesAreIgnored)
{
    UniverseNav n = MakeNav();
    const DVec3 good(50.0, 0.0, 0.0);
    n.Place(good);
    const double nan = std::nan(""), inf = std::numeric_limits<double>::infinity();
    n.Place(DVec3(nan, 0.0, 0.0));
    EXPECT_EQ(n.HoleRelative(), good);
    n.Place(DVec3(0.0, inf, 0.0));
    EXPECT_EQ(n.HoleRelative(), good);
    n.Move(DVec3(0.0, 0.0, nan));
    EXPECT_EQ(n.HoleRelative(), good);
}

// Follow is the app's per-frame rule: it places the tracker where the camera was put, leaves an
// exact tiered position alone when the camera only rounds it, and ignores a non-finite camera.
TEST(UniverseNav, FollowRepairsTheTrackerAndIgnoresANonFiniteCamera)
{
    UniverseNav n = MakeNav();
    n.Place(DVec3(std::nan(""), 0.0, 0.0));
    n.Follow(DVec3(50.0, 0.0, 0.0));
    EXPECT_LT(glm::length(n.HoleRelative() - DVec3(50.0, 0.0, 0.0)), 1e-12);

    // A move below the camera's rounding stays in the tracker: following the camera does not undo it.
    n.Move(DVec3(1e-12, 0.0, 0.0));
    const DVec3 moved = n.HoleRelative();
    n.Follow(moved - DVec3(1e-12, 0.0, 0.0));
    EXPECT_EQ(n.HoleRelative(), moved);

    const DVec3 before = n.HoleRelative();
    n.Follow(DVec3(std::nan(""), 0.0, 0.0));
    EXPECT_EQ(n.HoleRelative(), before);
    n.Follow(DVec3(-20.0, 5.0, 1.0));
    EXPECT_LT(glm::length(n.HoleRelative() - DVec3(-20.0, 5.0, 1.0)), 1e-12);
}
