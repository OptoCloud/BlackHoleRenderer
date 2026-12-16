// App/State/Scene.h: the scene owns the home hole's parameters as its BlackHole entry.

#include "App/State/Scene.h"

#include <gtest/gtest.h>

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
