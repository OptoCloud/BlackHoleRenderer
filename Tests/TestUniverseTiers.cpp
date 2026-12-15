// Tier switching (Universe/TierSwitch.h): entry radii, hysteresis, teleports and despawns.

#include <gtest/gtest.h>

#include "Universe/TierSwitch.h"

using namespace bhr;
using namespace bhr::universe;

namespace {

// A galaxy of 30 kpc radius at a fixed place, with a star 8.2 kpc from its centre (system
// radius 1000 AU) and a planet 1 AU from that star (influence radius 6.4e7 m, ten Earth radii).
struct World
{
    GalaxyAnchor galaxy;
    StarAnchor   star;
    BodyAnchor   body;

    World()
    {
        galaxy.centre   = CellPos{Cell{40, -7, 3}, DVec3(0.1, 0.2, -0.3)};
        galaxy.radiusPc = 30000.0;
        star.pos        = FromVector(DVec3(8200.0, 20.0, 0.0), kGalaxyGrid);
        star.radiusAu   = 1000.0;
        body.centreAu   = DVec3(1.0, 0.0, 0.0);
        body.influenceM = 6.4e7;
    }
    TierAnchors All() const { return TierAnchors{&galaxy, &star, &body}; }
};

// A camera in the universe tier `distMpc` from the galaxy's centre, along +x.
Location UniverseAt(const World& w, double distMpc)
{
    Location l;
    l.universe = Add(w.galaxy.centre, DVec3(distMpc, 0.0, 0.0), kUniverseGrid);
    return l;
}

} // namespace

TEST(UniverseTiers, NothingNearbyStaysInTheUniverse)
{
    World w;
    Location l = UniverseAt(w, 5.0);
    EXPECT_EQ(UpdateTier(l, TierAnchors{}), 0);
    EXPECT_EQ(l.tier, Tier::Universe);
    EXPECT_EQ(UpdateTier(l, w.All()), 0);      // 5 Mpc is far outside a 30 kpc galaxy
    EXPECT_EQ(l.tier, Tier::Universe);
}

TEST(UniverseTiers, TheGalaxyIsEnteredInsideItsRadius)
{
    World w;
    Location out = UniverseAt(w, 0.031);        // 31 kpc: just outside
    EXPECT_EQ(UpdateTier(out, w.All()), 0);
    Location in = UniverseAt(w, 0.029);         // 29 kpc: inside
    EXPECT_EQ(UpdateTier(in, w.All()), 1);
    EXPECT_EQ(in.tier, Tier::Galaxy);
    EXPECT_NEAR(Sub(in.galaxy, CellPos{}, kGalaxyGrid).x, 29000.0, 1e-3);
}

TEST(UniverseTiers, HysteresisKeepsTheGalaxyUntilWellOutside)
{
    World w;
    Location l = UniverseAt(w, 0.029);
    ASSERT_EQ(UpdateTier(l, w.All()), 1);
    Move(l, DVec3(2000.0, 0.0, 0.0));           // 31 kpc out: past the entry radius, inside 1.25x
    EXPECT_EQ(UpdateTier(l, w.All()), 0);
    EXPECT_EQ(l.tier, Tier::Galaxy);
    Move(l, DVec3(8000.0, 0.0, 0.0));           // 39 kpc: past 37.5 kpc
    EXPECT_EQ(UpdateTier(l, w.All()), 1);
    EXPECT_EQ(l.tier, Tier::Universe);
    EXPECT_NEAR(Distance(l.universe, w.galaxy.centre, kUniverseGrid), 0.039, 1e-9);
}

TEST(UniverseTiers, AHoveringCameraOnTheBoundaryDoesNotFlicker)
{
    World w;
    Location l = UniverseAt(w, 0.0299);
    int changes = 0;
    // Jitter 200 pc either side of the 30 kpc entry radius, a hundred frames.
    for (int i = 0; i < 100; ++i)
    {
        Move(l, DVec3(i % 2 ? 0.0004 : -0.0004, 0.0, 0.0) * (l.tier == Tier::Universe ? 1.0 : 1000.0));
        changes += UpdateTier(l, w.All());
    }
    EXPECT_LE(changes, 1) << "one entry at most, never a back and forth";
}

TEST(UniverseTiers, StarAndBodyAreEnteredAndLeftWithHysteresis)
{
    World w;
    Location l;
    l.tier     = Tier::Galaxy;
    l.universe = w.galaxy.centre;
    l.galaxy   = Add(w.star.pos, DVec3(0.0, 0.0, 800.0 / kAuPerPc), kGalaxyGrid);   // 800 AU from the star
    EXPECT_EQ(UpdateTier(l, w.All()), 1);
    EXPECT_EQ(l.tier, Tier::System);
    EXPECT_NEAR(glm::length(l.system), 800.0, 1e-6);

    // 1100 AU is past the 1000 AU entry radius but inside 1250 AU: stays.
    l.system = DVec3(0.0, 0.0, 1100.0);
    EXPECT_EQ(UpdateTier(l, w.All()), 0);
    EXPECT_EQ(l.tier, Tier::System);

    // Next to the planet (1 AU out on +x): 3e7 m from its centre is inside 6.4e7 m.
    l.system = w.body.centreAu + DVec3(0.0, 3.0e7 / kMetersPerAu, 0.0);
    EXPECT_EQ(UpdateTier(l, w.All()), 1);
    EXPECT_EQ(l.tier, Tier::Body);
    EXPECT_NEAR(glm::length(l.body), 3.0e7, 1e-2);

    // 7e7 m: past the entry radius, inside 8e7 m: stays. 9e7 m: leaves.
    l.body = DVec3(0.0, 7.0e7, 0.0);
    EXPECT_EQ(UpdateTier(l, w.All()), 0);
    l.body = DVec3(0.0, 9.0e7, 0.0);
    EXPECT_EQ(UpdateTier(l, w.All()), 1);
    EXPECT_EQ(l.tier, Tier::System);
}

TEST(UniverseTiers, ATeleportCrossesEveryTierInOneCall)
{
    World w;
    // Start in the universe, then put the camera 2e7 m from the planet's centre: the galaxy, the
    // star and the body are all entered inside one UpdateTier.
    Location l = UniverseAt(w, 1.0);
    // The camera's universe position: the galaxy centre plus the star plus the planet plus 2e7 m.
    const DVec3 pc = Sub(w.star.pos, CellPos{}, kGalaxyGrid)
                   + (w.body.centreAu + DVec3(0.0, 2.0e7 / kMetersPerAu, 0.0)) / kAuPerPc;
    l.universe = Add(w.galaxy.centre, pc / kPcPerMpc, kUniverseGrid);

    EXPECT_EQ(UpdateTier(l, w.All()), 3);
    EXPECT_EQ(l.tier, Tier::Body);
    // The camera was placed in the universe tier, where an offset of 0.1 Mpc is good to about
    // 1.4e-11 pc (430 km): that is the limit here, not the switching.
    EXPECT_NEAR(glm::length(l.body), 2.0e7, 1.0e6);
}

TEST(UniverseTiers, ATeleportWithinTheGalaxyIsGoodToAKilometreOrSo)
{
    World w;
    Location l;
    l.tier     = Tier::Galaxy;
    l.universe = w.galaxy.centre;
    const DVec3 pc = Sub(w.star.pos, CellPos{}, kGalaxyGrid)
                   + (w.body.centreAu + DVec3(0.0, 2.0e7 / kMetersPerAu, 0.0)) / kAuPerPc;
    l.galaxy = FromVector(pc, kGalaxyGrid);

    EXPECT_EQ(UpdateTier(l, w.All()), 2);       // star, then body
    EXPECT_EQ(l.tier, Tier::Body);
    // The camera was placed in the galaxy tier, where an offset of 200 pc is good to ~1 km.
    EXPECT_NEAR(glm::length(l.body), 2.0e7, 5.0e3);
}

TEST(UniverseTiers, FlyingOutLeavesTheTiersInOrder)
{
    World w;
    Location l;
    l.tier     = Tier::System;
    l.universe = w.galaxy.centre;
    l.galaxy   = w.star.pos;
    l.system   = w.body.centreAu + DVec3(0.0, 1.0e7 / kMetersPerAu, 0.0);
    ASSERT_EQ(UpdateTier(l, w.All()), 1);       // into the body's frame
    ASSERT_EQ(l.tier, Tier::Body);

    // Fly straight away in 10% steps of the current distance and log each tier change.
    std::vector<Tier> seen{l.tier};
    for (int i = 0; i < 400 && l.tier != Tier::Universe; ++i)
    {
        const double distM = l.tier == Tier::Body     ? glm::length(l.body)
                           : l.tier == Tier::System   ? glm::length(l.system) * kMetersPerAu
                                                      : glm::length(Sub(l.galaxy, CellPos{}, kGalaxyGrid)) * kMetersPerPc;
        const double step = 0.1 * distM;        // metres
        const double unit = l.tier == Tier::Body ? 1.0 : l.tier == Tier::System ? kMetersPerAu : kMetersPerPc;
        Move(l, DVec3(1.0, 0.0, 0.0) * (step / unit));
        if (UpdateTier(l, w.All()) > 0)
            seen.push_back(l.tier);
    }
    ASSERT_EQ(seen.size(), 4u);
    EXPECT_EQ(seen[0], Tier::Body);
    EXPECT_EQ(seen[1], Tier::System);
    EXPECT_EQ(seen[2], Tier::Galaxy);
    EXPECT_EQ(seen[3], Tier::Universe);
}

TEST(UniverseTiers, ADespawnedAnchorDropsTheTiersBelowIt)
{
    World w;
    Location l;
    l.tier     = Tier::Body;
    l.universe = w.galaxy.centre;
    l.galaxy   = w.star.pos;
    l.system   = w.body.centreAu;
    l.body     = DVec3(1.0e6, 0.0, 0.0);

    TierAnchors noStar{&w.galaxy, nullptr, &w.body};
    EXPECT_EQ(UpdateTier(l, noStar), 2);        // Body -> System -> Galaxy (the star is gone)
    EXPECT_EQ(l.tier, Tier::Galaxy);

    TierAnchors none{};
    EXPECT_EQ(UpdateTier(l, none), 1);          // the galaxy is gone too
    EXPECT_EQ(l.tier, Tier::Universe);
}
