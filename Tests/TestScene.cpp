// App/State/Scene.h: the scene owns the home hole's parameters as its BlackHole entry.

#include "App/State/Scene.h"
#include "App/FarTier.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstring>

using namespace bhr;
using universe::Kind;

TEST(Scene, HomeHoleIsRegistered)
{
    const Scene s;
    const universe::Handle h = s.HomeHandle();
    ASSERT_TRUE(h.Valid());
    EXPECT_EQ(h.kind, Kind::BlackHole);
    EXPECT_EQ(s.objects.Size(Kind::BlackHole), 1u);
    EXPECT_EQ(s.objects.Find(HomeHoleId()), h);
    EXPECT_EQ(universe::KindOf(HomeHoleId()), Kind::BlackHole);
    EXPECT_EQ(HomeHoleId(), HomeHoleId());                      // the same every call (and run)
    EXPECT_EQ(s.HoleParams(h), &s.HomeHole());
    const universe::ActiveObject* o = s.objects.Get(h);
    ASSERT_NE(o, nullptr);
    EXPECT_EQ(o->mass, s.HomeHole().mass);
    EXPECT_EQ(o->radius, s.HomeHole().OuterHorizon());
}

// The params start as the defaults the renderer used to own, and the GPU block agrees.
TEST(Scene, HomeHoleStartsAtTheDefaults)
{
    const Scene s;
    const GpuBlackHole a = ToGpu(s.HomeHole()), b = ToGpu(BlackHoleParams{});
    EXPECT_EQ(std::memcmp(&a, &b, sizeof(GpuBlackHole)), 0);
}

TEST(Scene, HoleParamsRejectsStaleAndOtherKinds)
{
    Scene s;
    const universe::InsertResult star = s.objects.Insert(universe::ActiveObject{
        .id = universe::MakeObjectId(Kind::Star, universe::Tier::Galaxy, universe::Cell{1, 2, 3}, 0)});
    ASSERT_TRUE(star.handle.Valid());
    EXPECT_EQ(s.HoleParams(star.handle), nullptr);
    EXPECT_EQ(s.HoleParams(universe::Handle{}), nullptr);

    const universe::InsertResult other = s.objects.Insert(universe::ActiveObject{
        .id = universe::MakeObjectId(Kind::BlackHole, universe::Tier::Universe, universe::Cell{9, 9, 9}, 0)});
    ASSERT_TRUE(other.handle.Valid());
    ASSERT_NE(s.HoleParams(other.handle), nullptr);
    EXPECT_NE(s.HoleParams(other.handle), &s.HomeHole());
    s.objects.Remove(other.handle);
    EXPECT_EQ(s.HoleParams(other.handle), nullptr);
}

// Filling the hole block with higher-ranked holes never evicts the home hole.
TEST(Scene, HomeHoleIsPinned)
{
    Scene s;
    for (uint32_t i = 0; i < 2 * kSceneHoleCapacity; ++i)
        (void) s.objects.Insert(universe::ActiveObject{
            .id   = universe::MakeObjectId(Kind::BlackHole, universe::Tier::Universe, universe::Cell{int64_t{i}, 0, 0}, 0),
            .rank = 1e300});
    EXPECT_EQ(s.objects.Size(Kind::BlackHole), kSceneHoleCapacity);
    EXPECT_EQ(s.objects.Find(HomeHoleId()), s.HomeHandle());
    EXPECT_EQ(s.HoleParams(s.HomeHandle()), &s.HomeHole());
}

// The hole's level is the far tier's choice (App/FarTier.h) away from the 5 % bands: Disc or finer
// where it traces, Point where it draws the sky only, Culled where it unloads.
TEST(Scene, HoleLevelMatchesTheFarTier)
{
    for (const double fovY : {0.3, 1.0, 1.6})
        for (const uint32_t height : {270u, 1080u, 2160u})
            for (const bool disk : {true, false})
            {
                BlackHoleParams hole;
                hole.diskEnabled = disk;
                const double p = fovY / height;
                int seen[3] = {0, 0, 0};
                for (double d = 2.0; d < 1e14; d *= 1.07)
                {
                    const DVec3 rel(d, 0.0, 0.0);
                    const FarTierState far = EvalFarTier({.mass = hole.mass, .rel = rel, .forward = -rel / d,
                                                          .fovY = fovY, .heightPx = height, .aspect = 16.0 / 9.0,
                                                          .tolerancePx = 1.0, .featureRadius = FarFeatureRadius(hole)},
                                                         FarTierState{});
                    const double ratioSky = d / (far.skyDist * hole.mass), ratioUnload = d / (far.unloadDist * hole.mass);
                    if (std::abs(ratioSky - 1.0) < 0.06 || std::abs(ratioUnload - 1.0) < 0.06)
                        continue;
                    const universe::Level level = universe::SelectLevel(HoleLevelInput(hole, {.camPos = rel, .radPerPx = p}));
                    ++seen[far.tier];
                    switch (far.tier)
                    {
                    case 0: ASSERT_GE(level, universe::Level::Disc) << d; break;
                    case 1: ASSERT_EQ(level, universe::Level::Point) << d; break;
                    default: ASSERT_EQ(level, universe::Level::Culled) << d; break;
                    }
                }
                EXPECT_GT(seen[0], 0);
                EXPECT_GT(seen[2], 0);
            }
}

// SelectHoleLevels syncs the entry from the params and keeps its level inside the band.
TEST(Scene, SelectHoleLevelsSyncsAndHolds)
{
    Scene s;
    s.HomeHole().mass   = 2.0;
    s.HomeHole().center = DVec3(5.0, 0.0, 0.0);
    const LevelView near{.camPos = DVec3(25.0, 0.0, 0.0), .radPerPx = 1e-3};
    s.SelectHoleLevels(near);
    const universe::ActiveObject* o = s.objects.Get(s.HomeHandle());
    EXPECT_EQ(o->world, DVec3(5.0, 0.0, 0.0));
    EXPECT_EQ(o->mass, 2.0);
    EXPECT_EQ(o->level, universe::Level::Surface);

    // Just past the traced boundary (by 3 %): a hole that was a disc stays one, a new one is a point.
    const universe::LevelInput at = HoleLevelInput(s.HomeHole(), near);
    const double dDisc = at.radius / at.footprint;
    const LevelView past{.camPos = s.HomeHole().center + DVec3(dDisc * 1.03, 0.0, 0.0), .radPerPx = 1e-3};
    s.objects.Get(s.HomeHandle())->level = universe::Level::Disc;
    s.SelectHoleLevels(past);
    EXPECT_EQ(s.objects.Get(s.HomeHandle())->level, universe::Level::Disc);
    s.objects.Get(s.HomeHandle())->level = universe::Level::Culled;
    s.SelectHoleLevels(past);
    EXPECT_EQ(s.objects.Get(s.HomeHandle())->level, universe::Level::Point);
}
