// The seeded universe (Universe/Generator.h): galaxies per universe cell, stars per fine cell.

#include <gtest/gtest.h>

#include <set>

#include "Universe/Generator.h"

using namespace bhr;
using namespace bhr::universe;

namespace {

constexpr uint64_t kSeed = 20261215;

bool SameStar(const Star& a, const Star& b)
{
    return a.id == b.id && a.cell == b.cell && a.off == b.off && a.luminositySolar == b.luminositySolar &&
           a.temperatureK == b.temperatureK && a.radiusSolar == b.radiusSolar;
}

// The 5 x 5 x 5 fine cells (50 pc a side) around the Sun in the Milky Way's frame.
std::vector<Star> StarsNearTheSun()
{
    const Galaxy mw = MilkyWay();
    std::vector<Star> all;
    for (int64_t x = 818; x <= 822; ++x)
        for (int64_t y = -2; y <= 2; ++y)
            for (int64_t z = 0; z <= 4; ++z)
            {
                const auto s = StarsInCell(mw, Cell{x, y, z});
                all.insert(all.end(), s.begin(), s.end());
            }
    return all;
}

} // namespace

TEST(UniverseGenerator, AUniverseCellAlwaysGivesTheSameGalaxies)
{
    const Cell c{37, -12, 5};
    const auto a = GalaxiesInCell(kSeed, c);
    // Ask for other cells in between: the answer must not depend on what was asked before.
    (void) GalaxiesInCell(kSeed, Cell{1, 2, 3});
    (void) GalaxiesInCell(kSeed + 1, c);
    const auto b = GalaxiesInCell(kSeed, c);
    ASSERT_EQ(a.size(), b.size());
    for (size_t i = 0; i < a.size(); ++i)
    {
        EXPECT_EQ(a[i].seed, b[i].seed);
        EXPECT_EQ(a[i].type, b[i].type);
        EXPECT_EQ(a[i].radiusPc, b[i].radiusPc);
        EXPECT_EQ(a[i].centre.off, b[i].centre.off);
    }
}

TEST(UniverseGenerator, DifferentSeedsGiveDifferentUniverses)
{
    // Over 8000 cells each seed has about 400 galaxies. The two universes must put them in
    // different places: no cell may hold the same first galaxy in both.
    int both = 0, same = 0;
    for (int64_t x = 100; x < 120; ++x)
        for (int64_t y = 100; y < 120; ++y)
            for (int64_t z = 100; z < 120; ++z)
            {
                const auto a = GalaxiesInCell(1, Cell{x, y, z});
                const auto b = GalaxiesInCell(2, Cell{x, y, z});
                if (!a.empty() && !b.empty())
                {
                    ++both;
                    if (a[0].centre.off == b[0].centre.off) ++same;
                }
            }
    EXPECT_GT(both, 5);        // ~8000 * 0.05^2 cells have one in each
    EXPECT_EQ(same, 0);
}

TEST(UniverseGenerator, GalaxyDensityAndTypesMatchTheModel)
{
    int count = 0, disks = 0;
    for (int64_t x = 100; x < 120; ++x)
        for (int64_t y = 100; y < 120; ++y)
            for (int64_t z = 100; z < 120; ++z)
                for (const Galaxy& g : GalaxiesInCell(kSeed, Cell{x, y, z}))
                {
                    ++count;
                    if (g.type == GalaxyType::Disk) ++disks;
                }
    // 8000 cells of 1 Mpc^3 at 0.05 per Mpc^3: 400 expected, sigma 20.
    EXPECT_GT(count, 330);
    EXPECT_LT(count, 470);
    const double diskShare = static_cast<double>(disks) / count;
    EXPECT_GT(diskShare, 0.6);
    EXPECT_LT(diskShare, 0.8);
}

TEST(UniverseGenerator, GalaxiesAreWellFormed)
{
    int checked = 0;
    for (int64_t x = 50; x < 70; ++x)
        for (int64_t y = 50; y < 70; ++y)
            for (const Galaxy& g : GalaxiesInCell(kSeed, Cell{x, y, 7}))
            {
                ++checked;
                EXPECT_GE(g.radiusPc, 3000.0);
                EXPECT_LE(g.radiusPc, 60000.0);
                EXPECT_NEAR(glm::length(g.spinAxis), 1.0, 1e-12);
                EXPECT_GT(g.flattening, 0.0);
                EXPECT_LE(g.flattening, 1.0);
                EXPECT_GE(g.densityMul, 0.25);
                EXPECT_LE(g.densityMul, 3.0);
                EXPECT_EQ(g.cell, (Cell{x, y, 7}));
                EXPECT_LT(std::abs(g.centre.off.x), 0.5 + 1e-12);   // inside its own cell
                if (g.type == GalaxyType::Disk)
                    EXPECT_EQ(g.flattening, 1.0);
            }
    EXPECT_GT(checked, 0);
}

TEST(UniverseGenerator, TheMilkyWayIsFixedAtTheOrigin)
{
    const auto cell0 = GalaxiesInCell(kSeed, Cell{0, 0, 0});
    ASSERT_FALSE(cell0.empty());
    EXPECT_TRUE(cell0[0].milkyWay);
    EXPECT_EQ(cell0[0].index, 0u);
    EXPECT_EQ(cell0[0].type, GalaxyType::Disk);
    EXPECT_EQ(cell0[0].radiusPc, kMilkyWayRadiusPc);
    // The same for every seed: it is not generated.
    EXPECT_EQ(GalaxiesInCell(kSeed + 99, Cell{0, 0, 0})[0].seed, cell0[0].seed);
    // Nothing is generated on top of it.
    for (size_t i = 1; i < cell0.size(); ++i)
        EXPECT_GE(Distance(cell0[i].centre, CellPos{}, kUniverseGrid), 0.1);
    // And no other cell claims to be the Milky Way.
    for (const Galaxy& g : GalaxiesInCell(kSeed, Cell{1, 0, 0}))
        EXPECT_FALSE(g.milkyWay);
}

TEST(UniverseGenerator, EveryGalaxyHasARightHandedOrthonormalFrame)
{
    std::vector<Galaxy> all{MilkyWay()};
    for (int64_t x = 0; x < 15; ++x)
        for (int64_t y = 0; y < 15; ++y)
            for (const Galaxy& g : GalaxiesInCell(kSeed, Cell{x + 30, y + 30, 5}))
                all.push_back(g);
    ASSERT_GT(all.size(), 5u);
    for (const Galaxy& g : all)
    {
        const glm::dmat3 m = GalaxyToTier(g);
        EXPECT_NEAR(glm::length(m[0]), 1.0, 1e-12);
        EXPECT_NEAR(glm::length(m[1]), 1.0, 1e-12);
        EXPECT_NEAR(glm::dot(m[0], m[1]), 0.0, 1e-12);
        EXPECT_NEAR(glm::dot(m[0], m[2]), 0.0, 1e-12);
        EXPECT_NEAR(glm::length(glm::cross(m[0], m[1]) - m[2]), 0.0, 1e-12);   // right-handed
        EXPECT_NEAR(glm::length(m[2] - glm::normalize(g.spinAxis)), 0.0, 1e-12);
    }
}

TEST(UniverseGenerator, TheMilkyWayFrameMatchesTheShadersGalacticBasis)
{
    const glm::dmat3 m = GalaxyToTier(MilkyWay());
    // The Sun is at +x, so the galactic centre is toward -x: the shader's SkyCentre.
    const DVec3 centreDir = -m[0];
    EXPECT_NEAR(centreDir.x, -0.906949, 1e-5);
    EXPECT_NEAR(centreDir.y, -0.322237, 1e-5);
    EXPECT_NEAR(centreDir.z, 0.271304, 1e-5);
    // z = SkyPole, and y = -SkyEast (the shader's (pole, centre, east) is right-handed).
    EXPECT_NEAR(m[2].x, 0.119952, 1e-5);
    EXPECT_NEAR(m[1].x, -0.403800, 1e-5);
    EXPECT_NEAR(m[1].y, 0.848472, 1e-5);
}

TEST(UniverseGenerator, GalaxyStarsAreUnrelatedAcrossGalaxies)
{
    // Every generated galaxy has its own star seed.
    std::set<uint64_t> seeds;
    int n = 0;
    for (int64_t x = 0; x < 30; ++x)
        for (const Galaxy& g : GalaxiesInCell(kSeed, Cell{x, 40, 40}))
        {
            seeds.insert(g.seed);
            ++n;
        }
    EXPECT_EQ(static_cast<int>(seeds.size()), n);
}

TEST(UniverseGenerator, AFineCellAlwaysGivesTheSameStars)
{
    const Galaxy mw = MilkyWay();
    const Cell c{820, 3, 2};
    const auto a = StarsInCell(mw, c);
    (void) StarsInCell(mw, Cell{1, 1, 1});               // other cells in between
    (void) StarsInCell(GalaxiesInCell(kSeed, Cell{5, 5, 5}).empty() ? mw : GalaxiesInCell(kSeed, Cell{5, 5, 5})[0], c);
    const auto b = StarsInCell(mw, c);
    ASSERT_EQ(a.size(), b.size());
    ASSERT_GT(a.size(), 10u);
    for (size_t i = 0; i < a.size(); ++i)
        EXPECT_TRUE(SameStar(a[i], b[i]));
}

TEST(UniverseGenerator, StarIdsAreUniqueAndPositionsStayInTheirCell)
{
    const Galaxy mw = MilkyWay();
    std::set<uint64_t> ids;
    size_t n = 0;
    for (int64_t x = 819; x <= 821; ++x)
        for (int64_t y = -1; y <= 1; ++y)
            for (int64_t z = 1; z <= 3; ++z)
                for (const Star& s : StarsInCell(mw, Cell{x, y, z}))
                {
                    ids.insert(s.id);
                    ++n;
                    EXPECT_EQ(s.cell, (Cell{x, y, z}));
                    for (int i = 0; i < 3; ++i)
                    {
                        EXPECT_GE(s.off[i], -0.5 * kStarCellPc);
                        EXPECT_LT(s.off[i], 0.5 * kStarCellPc);
                    }
                }
    EXPECT_GT(n, 1000u);
    EXPECT_EQ(ids.size(), n);
}

TEST(UniverseGenerator, TheNeighbourhoodOfTheSunHasTheLocalDensity)
{
    const auto stars = StarsNearTheSun();
    // 125 cells of 1000 pc^3 at 0.0698 stars per pc^3: 8725, Poisson sigma 93.
    const double expected = kLocalStarDensity * 125000.0;
    EXPECT_NEAR(static_cast<double>(stars.size()), expected, 0.06 * expected);
}

TEST(UniverseGenerator, TheLuminosityFunctionIsTheShadersOne)
{
    const auto stars = StarsNearTheSun();
    ASSERT_GT(stars.size(), 5000u);
    size_t dwarfs = 0, bright = 0;
    for (const Star& s : stars)
    {
        if (s.luminositySolar < 0.0128f) ++dwarfs;      // the two faintest bands: 57 % of all stars
        if (s.luminositySolar >= 0.8f)   ++bright;      // the Sun and brighter: 4 %
    }
    const double n = static_cast<double>(stars.size());
    EXPECT_NEAR(dwarfs / n, 0.04 / 0.0698, 0.03);
    EXPECT_NEAR(bright / n, 0.0405, 0.01);
}

TEST(UniverseGenerator, StarRadiusFollowsLuminosityAndTemperature)
{
    for (const Star& s : StarsNearTheSun())
    {
        const double r = std::sqrt(static_cast<double>(s.luminositySolar)) * std::pow(5772.0 / s.temperatureK, 2.0);
        EXPECT_NEAR(s.radiusSolar, r, 1e-4 * r);
        EXPECT_GT(s.massSolar, 0.0f);
    }
}

TEST(UniverseGenerator, TheMilkyWayDensityHasTheDiskBulgeAndEdge)
{
    const Galaxy mw = MilkyWay();
    // At the Sun the shape is 1 by construction.
    EXPECT_NEAR(StarDensity(mw, DVec3(kSunRadiusPc, 0.0, kSunHeightPc)), kLocalStarDensity, 0.01 * kLocalStarDensity);
    // Three thin-disk scale heights up: a small fraction.
    EXPECT_LT(StarDensity(mw, DVec3(kSunRadiusPc, 0.0, kSunHeightPc + 900.0)), 0.12 * kLocalStarDensity);
    // Past the disk's edge: almost nothing.
    EXPECT_LT(StarDensity(mw, DVec3(25000.0, 0.0, 0.0)), 1e-3 * kLocalStarDensity);
    // The bulge is denser than the cell can hold, so the density is clipped there.
    const double cap = kMaxStarsPerCell / (kStarCellPc * kStarCellPc * kStarCellPc);
    EXPECT_DOUBLE_EQ(StarDensity(mw, DVec3(0.0)), cap);
    const auto core = StarsInCell(mw, Cell{0, 0, 0});
    EXPECT_LE(core.size(), static_cast<size_t>(kMaxStarsPerCell));
    EXPECT_GT(core.size(), 1500u);
}

TEST(UniverseGenerator, AnEllipticalHasACoreAndAFlatteningAndAnEdge)
{
    Galaxy e;
    e.seed = 77;
    e.type = GalaxyType::Elliptical;
    e.radiusPc = 10000.0;
    e.flattening = 0.5;

    const double core = StarDensity(e, DVec3(0.0));
    EXPECT_NEAR(core, 15.0 * kLocalStarDensity, 1e-6);              // 1.05 per pc^3, under the cap
    EXPECT_LT(StarDensity(e, DVec3(2000.0, 0.0, 0.0)), 0.5 * core); // a = radius / 5: well down by there
    // Flattened along z: the same distance along z is further out in the profile.
    EXPECT_LT(StarDensity(e, DVec3(0.0, 0.0, 3000.0)), StarDensity(e, DVec3(3000.0, 0.0, 0.0)));
    EXPECT_LT(StarDensity(e, DVec3(30000.0, 0.0, 0.0)), 1e-6);
    EXPECT_TRUE(StarsInCell(e, Cell{3000, 0, 0}).empty());          // 30 kpc out: no stars
    EXPECT_GT(StarsInCell(e, Cell{0, 0, 0}).size(), 500u);
}

TEST(UniverseGenerator, ADiskGalaxyScalesTheMilkyWaysShapeWithItsRadius)
{
    Galaxy big;
    big.seed = 5;
    big.type = GalaxyType::Disk;
    big.radiusPc = 2.0 * kMilkyWayRadiusPc;
    // Twice the size: the Sun-like point is twice as far out, and the shape there is 1.
    EXPECT_NEAR(StarDensity(big, DVec3(2.0 * kSunRadiusPc, 0.0, 2.0 * kSunHeightPc)), kLocalStarDensity,
                0.01 * kLocalStarDensity);
    big.densityMul = 2.0;
    EXPECT_NEAR(StarDensity(big, DVec3(2.0 * kSunRadiusPc, 0.0, 2.0 * kSunHeightPc)), 2.0 * kLocalStarDensity,
                0.02 * kLocalStarDensity);
}

TEST(UniverseGenerator, RegridKeepsAPositionExact)
{
    const Cell fine{-12345, 678, 9};
    const DVec3 off(1.2, -3.4, 4.9);
    const CellPos g = Regrid(CellPos{fine, off}, kStarGrid, kGalaxyGrid);
    for (int i = 0; i < 3; ++i)
    {
        EXPECT_GE(g.off[i], -500.0);
        EXPECT_LT(g.off[i], 500.0);
    }
    const DVec3 abs = Sub(g, CellPos{}, kGalaxyGrid);
    EXPECT_NEAR(abs.x, -123450.0 + 1.2, 1e-6);
    EXPECT_NEAR(abs.y, 6780.0 - 3.4, 1e-6);
    EXPECT_NEAR(abs.z, 90.0 + 4.9, 1e-6);

    const CellPos back = Regrid(g, kGalaxyGrid, kStarGrid);
    EXPECT_LT(Distance(back, CellPos{fine, off}, kStarGrid), 1e-9);
}

TEST(UniverseGenerator, AStarCanBecomeAStarAnchor)
{
    const Galaxy mw = MilkyWay();
    const auto stars = StarsInCell(mw, Cell{820, 0, 2});
    ASSERT_FALSE(stars.empty());
    const CellPos pos = StarGalaxyPos(stars[0]);
    const DVec3 abs = Sub(pos, CellPos{}, kGalaxyGrid);
    EXPECT_NEAR(abs.x, 8200.0 + stars[0].off.x, 1e-6);
    EXPECT_NEAR(abs.y, 0.0 + stars[0].off.y, 1e-6);
    EXPECT_NEAR(abs.z, 20.0 + stars[0].off.z, 1e-6);
}
