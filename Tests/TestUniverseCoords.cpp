// Tiered coordinates (Universe/Coords.h): cells, exact differences far from the origin, and
// the handoffs between the universe, galaxy and system tiers.

#include <gtest/gtest.h>

#include "Universe/Coords.h"

using namespace bhr;
using namespace bhr::universe;

namespace {

// The camera's offset must stay within half a cell on every axis.
void ExpectCentred(const CellPos& p, const Grid& g)
{
    const double h = 0.5 * g.cell;
    for (int i = 0; i < 3; ++i)
    {
        EXPECT_GE(p.off[i], -h) << "axis " << i;
        EXPECT_LT(p.off[i], h) << "axis " << i;
    }
}

} // namespace

TEST(UniverseCoords, NormalizeKeepsTheOffsetWithinHalfACell)
{
    const Grid g = kGalaxyGrid;   // 1000 pc
    // Just inside, exactly on, and well past the half-cell edge; both signs.
    for (double v : {0.0, 499.999, 500.0, -500.0, -500.001, 1499.0, -1499.0, 12345.678, -98765.4321})
    {
        const CellPos p = Normalize(CellPos{Cell{}, DVec3(v, -v, 0.5 * v)}, g);
        ExpectCentred(p, g);
        // The position itself did not change.
        const DVec3 back = Sub(p, CellPos{}, g);
        EXPECT_NEAR(back.x, v, 1e-9);
        EXPECT_NEAR(back.y, -v, 1e-9);
        EXPECT_NEAR(back.z, 0.5 * v, 1e-9);
    }
}

TEST(UniverseCoords, TheHalfCellEdgeBelongsToTheNextCell)
{
    const CellPos p = Normalize(CellPos{Cell{}, DVec3(500.0, -500.0, 0.0)}, kGalaxyGrid);
    EXPECT_EQ(p.cell.x, 1);
    EXPECT_DOUBLE_EQ(p.off.x, -500.0);
    EXPECT_EQ(p.cell.y, 0);            // -500 is already the inclusive lower edge
    EXPECT_DOUBLE_EQ(p.off.y, -500.0);
}

TEST(UniverseCoords, NegativeCellsAreHandledLikePositiveOnes)
{
    const CellPos p = FromVector(DVec3(-2500.0, 0.0, -1000.0), kGalaxyGrid);
    EXPECT_EQ(p.cell.x, -2);           // -2500 = -2 * 1000 - 500: the lower edge belongs to its own cell
    ExpectCentred(p, kGalaxyGrid);
    EXPECT_NEAR(Sub(p, CellPos{}, kGalaxyGrid).x, -2500.0, 1e-9);
    EXPECT_EQ(p.cell.z, -1);
    EXPECT_NEAR(p.off.z, 0.0, 1e-12);
}

TEST(UniverseCoords, MovingManyCellsEqualsOneBigMove)
{
    const Grid g = kGalaxyGrid;
    CellPos a = FromVector(DVec3(123.4, -56.7, 890.1), g);
    CellPos b = a;
    const DVec3 step(333.3, -777.7, 1234.5);
    for (int i = 0; i < 1000; ++i)
        a = Add(a, step, g);
    b = Add(b, step * 1000.0, g);
    // 1000 additions accumulate rounding ~1e-13 each at the 1e6 pc scale.
    EXPECT_LT(Distance(a, b, g), 1e-6);
    ExpectCentred(a, g);
}

TEST(UniverseCoords, NearbyPositionsStayExactFarFromTheOrigin)
{
    const Grid g = kGalaxyGrid;
    // 1e15 pc from the origin (a million Gpc): a plain double has a spacing of 0.125 pc there.
    CellPos p = CellPos{Cell{1'000'000'000'000, -1'000'000'000'000, 7}, DVec3(0.0)};
    const CellPos q = Add(p, DVec3(0.001, 0.0, 0.0), g);
    const CellPos r = Add(q, DVec3(0.001, 0.0, 0.0), g);
    EXPECT_NEAR(Sub(r, p, g).x, 0.002, 1e-15);

    const double naive = (1.0e15 + 0.001 + 0.001) - 1.0e15;
    EXPECT_GT(std::abs(naive - 0.002), 1e-3) << "a plain double cannot hold this, which is the point";
}

TEST(UniverseCoords, ADifferenceDoesNotDependOnWhereTheCameraIs)
{
    const Grid g = kGalaxyGrid;
    const DVec3 d(12.345678901234, -0.000001234, 5.5);
    CellPos near_ = FromVector(DVec3(10.0, 20.0, 30.0), g);
    CellPos far_  = CellPos{Cell{900'000'000'000, 5, -900'000'000'000}, DVec3(10.0, 20.0, 30.0)};
    const DVec3 a = Sub(Add(near_, d, g), near_, g);
    const DVec3 b = Sub(Add(far_, d, g), far_, g);
    for (int i = 0; i < 3; ++i)
        EXPECT_NEAR(a[i], b[i], 1e-12) << "axis " << i;
}

TEST(UniverseCoords, EnteringAGalaxyKeepsTheCameraWhereItWas)
{
    // The camera is 0.1 Mpc (100 kpc) from the galaxy's centre, in the x direction.
    const CellPos centre = CellPos{Cell{3, -2, 7}, DVec3(0.2, -0.1, 0.05)};
    Location l;
    l.universe = CellPos{Cell{3, -2, 7}, DVec3(0.3, -0.1, 0.05)};

    const Location g = EnterGalaxy(l, centre);
    EXPECT_EQ(g.tier, Tier::Galaxy);
    EXPECT_EQ(g.universe.cell, centre.cell);
    const DVec3 pc = Sub(g.galaxy, CellPos{}, kGalaxyGrid);
    EXPECT_NEAR(pc.x, 1.0e5, 1e-6);          // 0.1 Mpc in pc
    EXPECT_NEAR(pc.y, 0.0, 1e-6);
    EXPECT_NEAR(pc.z, 0.0, 1e-6);
    ExpectCentred(g.galaxy, kGalaxyGrid);
}

TEST(UniverseCoords, GalaxyRoundTripReturnsTheSameUniversePosition)
{
    const CellPos centre = CellPos{Cell{-40'000, 12, 999}, DVec3(-0.31, 0.27, 0.11)};
    Location l;
    l.universe = Add(centre, DVec3(0.05, -0.02, 0.4), kUniverseGrid);   // 0.4 Mpc off in z

    const Location back = LeaveGalaxy(EnterGalaxy(l, centre));
    EXPECT_EQ(back.tier, Tier::Universe);
    // 1e-10 Mpc is 1e-4 pc (3e12 m): a universe-tier offset is good to a few thousand km.
    EXPECT_LT(Distance(back.universe, l.universe, kUniverseGrid), 1e-10);
}

TEST(UniverseCoords, EnteringASystemGivesTheOffsetInAu)
{
    // A star 0.001 pc (206.265 AU) from the camera, along +y.
    const CellPos star = FromVector(DVec3(8200.0, 20.0, 0.0), kGalaxyGrid);   // 8.2 kpc out
    Location l;
    l.tier   = Tier::Galaxy;
    l.galaxy = Add(star, DVec3(0.0, 0.001, 0.0), kGalaxyGrid);

    const Location s = EnterSystem(l, star);
    EXPECT_EQ(s.tier, Tier::System);
    EXPECT_NEAR(s.system.x, 0.0, 1e-9);
    EXPECT_NEAR(s.system.y, 0.001 * kAuPerPc, 1e-6);
    EXPECT_NEAR(s.system.z, 0.0, 1e-9);
    EXPECT_NEAR(s.system.y, 206.265, 1e-3);
    EXPECT_EQ(s.galaxy.cell, star.cell);
}

TEST(UniverseCoords, SystemRoundTripIsExactToTheGalaxyTiersPrecision)
{
    const CellPos star = CellPos{Cell{8, 0, 0}, DVec3(200.0, -313.0, 17.0)};   // 8.2 kpc out
    Location l;
    l.tier   = Tier::Galaxy;
    l.galaxy = Add(star, DVec3(0.0003, -0.0007, 0.0001), kGalaxyGrid);

    const Location back = LeaveSystem(EnterSystem(l, star));
    EXPECT_EQ(back.tier, Tier::Galaxy);
    // The galaxy-tier offsets (about 300 pc) carry a double's spacing of ~3e-14 pc, about a
    // kilometre; the round trip stays within a couple of those.
    const double errPc = Distance(back.galaxy, l.galaxy, kGalaxyGrid);
    EXPECT_LT(errPc * kMetersPerPc, 5.0e3);
}

TEST(UniverseCoords, WholeDescentFromTheUniverseToASystemAndBack)
{
    const CellPos centre = CellPos{Cell{100, 100, 100}, DVec3(0.0)};
    const CellPos star   = FromVector(DVec3(8200.0, 0.0, 20.0), kGalaxyGrid);

    // Start 2 Mpc from the galaxy, fly in, drop into the star's system, and fly out the same way.
    Location l;
    l.universe = Add(centre, DVec3(2.0, 0.0, 0.0), kUniverseGrid);
    const Location start = l;

    l = EnterGalaxy(l, centre);
    EXPECT_NEAR(Sub(l.galaxy, CellPos{}, kGalaxyGrid).x, 2.0e6, 1e-3);
    Move(l, DVec3(-2.0e6 + 8200.0 + 0.002, 0.0, 20.0));      // 0.002 pc (412 AU) short of the star
    l = EnterSystem(l, star);
    EXPECT_NEAR(glm::length(l.system), 0.002 * kAuPerPc, 1e-3);
    Move(l, DVec3(10.0, 0.0, 0.0));                           // a burn inside the system
    Move(l, DVec3(-10.0, 0.0, 0.0));
    l = LeaveSystem(l);
    Move(l, DVec3(2.0e6 - 8200.0 - 0.002, 0.0, -20.0));
    l = LeaveGalaxy(l);

    EXPECT_EQ(l.tier, Tier::Universe);
    EXPECT_LT(Distance(l.universe, start.universe, kUniverseGrid), 1e-9);   // 1e-3 pc
}

TEST(UniverseCoords, WalkingOnAPlanetResolvesAMillimetreStep)
{
    // A planet 5 AU from its star, the camera on its surface (6371 km from the centre).
    const DVec3 planetAu(5.0, 0.0, 0.0);
    Location l;
    l.tier   = Tier::System;
    l.system = planetAu + DVec3(6.371e6 / kMetersPerAu, 0.0, 0.0);
    l = EnterBody(l, planetAu);
    EXPECT_EQ(l.tier, Tier::Body);
    EXPECT_NEAR(l.body.x, 6.371e6, 1e-3);          // the handoff itself is good to the system tier

    // A thousand 1 mm steps, 1 m in all, along the surface.
    const double x0 = l.body.x;
    for (int i = 0; i < 1000; ++i)
        Move(l, DVec3(0.0, 0.001, 0.0));
    EXPECT_NEAR(l.body.y, 1.0, 1e-5);
    EXPECT_DOUBLE_EQ(l.body.x, x0);

    // The same walk in the system tier (AU from the star, 5 AU out) quantises each step to the
    // spacing of a double there, 0.12 mm, and drifts by centimetres: the reason for the tier.
    double y = 5.0 * kMetersPerAu;
    const double y0 = y;
    for (int i = 0; i < 1000; ++i)
        y += 0.001;
    EXPECT_GT(std::abs((y - y0) - 1.0), 1e-3);
}

TEST(UniverseCoords, BodyRoundTripIsGoodToTheSystemTiersPrecision)
{
    const DVec3 planetAu(5.2, -1.3, 0.2);
    Location l;
    l.tier   = Tier::System;
    l.system = planetAu + DVec3(2.0e6, 3.0e6, -1.0e6) / kMetersPerAu;
    const Location back = LeaveBody(EnterBody(l, planetAu));
    EXPECT_EQ(back.tier, Tier::System);
    EXPECT_LT(glm::length(back.system - l.system) * kMetersPerAu, 1e-3);
}

TEST(UniverseCoords, MoveWorksInEveryTier)
{
    Location l;
    Move(l, DVec3(2.5, 0.0, 0.0));                    // Universe: Mpc
    EXPECT_EQ(l.universe.cell.x, 3);
    EXPECT_NEAR(l.universe.off.x, -0.5, 1e-12);

    l.tier = Tier::Galaxy;
    Move(l, DVec3(0.0, 2600.0, 0.0));                 // Galaxy: pc
    EXPECT_EQ(l.galaxy.cell.y, 3);
    EXPECT_NEAR(l.galaxy.off.y, -400.0, 1e-9);

    l.tier = Tier::System;
    Move(l, DVec3(1.0, 2.0, 3.0));                    // System: AU, no cells
    EXPECT_DOUBLE_EQ(l.system.z, 3.0);

    l.tier = Tier::Body;
    Move(l, DVec3(0.5, 0.0, 0.0));                    // Body: metres
    EXPECT_DOUBLE_EQ(l.body.x, 0.5);
}

TEST(UniverseCoords, UnitConstantsAreConsistent)
{
    EXPECT_NEAR(kAuPerPc, 206264.806, 1e-2);
    EXPECT_NEAR(kMetersPerPc / kMetersPerAu, kAuPerPc, 1e-9);
    EXPECT_DOUBLE_EQ(kPcPerMpc, 1.0e6);
}
