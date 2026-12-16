// Universe/ActiveSet.h: slots and generations, eviction by rank, the id table under churn, the
// hierarchy pass, TopK, determinism, and no allocation after construction.

#include "Universe/ActiveSet.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <new>
#include <random>
#include <unordered_map>
#include <vector>

// Counts every global operator new in this test binary, so a test can check that a stretch of
// code allocated nothing. Plain malloc / free underneath, the same as the default.
namespace {
std::atomic<uint64_t> g_allocations{0};
}
void* operator new(size_t n)
{
    ++g_allocations;
    if (void* p = std::malloc(n ? n : 1))
        return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }

using namespace bhr::universe;
using bhr::DVec3;

namespace {

ObjectId Id(Kind k, uint32_t i) { return MakeObjectId(k, Tier::Galaxy, Cell{int64_t{i} / 7, 0, 0}, i % 7, 42); }

ActiveObject Obj(Kind k, uint32_t i, double rank = 0.0, Handle parent = {}, DVec3 local = DVec3(0.0))
{
    ActiveObject o;
    o.id     = Id(k, i);
    o.rank   = rank;
    o.parent = parent;
    o.local  = local;
    return o;
}

constexpr ActiveSetCapacity kSmall{{8, 8, 8, 8, 4}};

} // namespace

TEST(UniverseActiveSet, InsertFindRemove)
{
    ActiveSet set(kSmall);
    const InsertResult a = set.Insert(Obj(Kind::Star, 1));
    ASSERT_EQ(a.status, InsertStatus::Inserted);
    EXPECT_EQ(a.handle.kind, Kind::Star);
    EXPECT_EQ(set.Find(Id(Kind::Star, 1)), a.handle);
    EXPECT_EQ(set.Size(Kind::Star), 1u);
    EXPECT_EQ(set.Get(a.handle)->id, Id(Kind::Star, 1));

    // The same id again: the existing object, unchanged.
    const InsertResult again = set.Insert(Obj(Kind::Star, 1, 5.0));
    EXPECT_EQ(again.status, InsertStatus::Existing);
    EXPECT_EQ(again.handle, a.handle);
    EXPECT_EQ(set.Get(a.handle)->rank, 0.0);

    EXPECT_TRUE(set.Remove(a.handle));
    EXPECT_FALSE(set.Remove(a.handle));
    EXPECT_FALSE(set.Find(Id(Kind::Star, 1)).Valid());
    EXPECT_EQ(set.Get(a.handle), nullptr);
    EXPECT_EQ(set.Size(Kind::Star), 0u);

    // An invalid id is refused.
    EXPECT_EQ(set.Insert(ActiveObject{}).status, InsertStatus::Rejected);
}

// A removed object's handle stays dead when its slot is reused.
TEST(UniverseActiveSet, GenerationInvalidatesStaleHandles)
{
    ActiveSet set(kSmall);
    const Handle old = set.Insert(Obj(Kind::Planet, 1)).handle;
    set.Remove(old);
    const Handle fresh = set.Insert(Obj(Kind::Planet, 2)).handle;
    EXPECT_EQ(fresh.slot, old.slot);
    EXPECT_NE(fresh.generation, old.generation);
    EXPECT_EQ(set.Get(old), nullptr);
    ASSERT_NE(set.Get(fresh), nullptr);
    EXPECT_EQ(set.Get(fresh)->id, Id(Kind::Planet, 2));
    // A handle of the wrong kind does not reach another block.
    Handle wrongKind = fresh;
    wrongKind.kind = Kind::Moon;
    EXPECT_EQ(set.Get(wrongKind), nullptr);
}

TEST(UniverseActiveSet, EvictsTheLowestRankWhenFull)
{
    ActiveSet set(kSmall);
    std::vector<Handle> h;
    for (uint32_t i = 0; i < 4; ++i)
        h.push_back(set.Insert(Obj(Kind::BlackHole, i, 10.0 + i)).handle);
    EXPECT_EQ(set.Size(Kind::BlackHole), 4u);

    // Ranking no higher than the lowest (10): rejected, nothing changes.
    EXPECT_EQ(set.Insert(Obj(Kind::BlackHole, 9, 10.0)).status, InsertStatus::Rejected);
    EXPECT_EQ(set.Size(Kind::BlackHole), 4u);

    const InsertResult r = set.Insert(Obj(Kind::BlackHole, 10, 11.5));
    ASSERT_EQ(r.status, InsertStatus::Evicted);
    EXPECT_EQ(r.evicted, Id(Kind::BlackHole, 0));
    EXPECT_EQ(set.Get(h[0]), nullptr);
    EXPECT_FALSE(set.Find(Id(Kind::BlackHole, 0)).Valid());
    EXPECT_EQ(set.Find(Id(Kind::BlackHole, 10)), r.handle);
    EXPECT_EQ(set.Size(Kind::BlackHole), 4u);
    // Other kinds are untouched by a full hole block.
    EXPECT_EQ(set.Insert(Obj(Kind::Star, 0)).status, InsertStatus::Inserted);
}

// Random inserts and removes against std::unordered_map: the table never loses or invents an id.
TEST(UniverseActiveSet, TableMatchesUnorderedMapUnderChurn)
{
    constexpr ActiveSetCapacity cap{{300, 50, 50, 50, 10}};
    ActiveSet set(cap);
    std::unordered_map<uint64_t, Handle> ref;
    std::mt19937_64 rng(7);
    for (int step = 0; step < 200000; ++step)
    {
        const uint32_t i = static_cast<uint32_t>(rng() % 1000);
        const ObjectId id = Id(Kind::Star, i);
        if (rng() % 2)
        {
            const InsertResult r = set.Insert(Obj(Kind::Star, i));
            if (r.status == InsertStatus::Inserted)
            {
                ASSERT_FALSE(ref.contains(id.value));
                ref[id.value] = r.handle;
            }
            else if (r.status == InsertStatus::Existing)
                ASSERT_EQ(ref.at(id.value), r.handle);
            else
                ASSERT_EQ(ref.size(), cap[Kind::Star]);   // all ranks equal: full means rejected
        }
        else
        {
            const auto it = ref.find(id.value);
            ASSERT_EQ(set.Remove(set.Find(id)), it != ref.end());
            if (it != ref.end())
                ref.erase(it);
        }
        if (step % 997 == 0)
        {
            ASSERT_EQ(set.Size(Kind::Star), ref.size());
            for (uint32_t j = 0; j < 1000; ++j)
            {
                const ObjectId q = Id(Kind::Star, j);
                const auto it = ref.find(q.value);
                ASSERT_EQ(set.Find(q), it == ref.end() ? Handle{} : it->second) << step << " " << j;
            }
        }
    }
}

TEST(UniverseActiveSet, HierarchyResolvesParentsFirst)
{
    ActiveSet set(kSmall);
    // A chain across blocks, with the hole (last block) hanging off the moon: the pass walks
    // up to the root first, whatever the block order.
    const Handle star   = set.Insert(Obj(Kind::Star, 1, 0.0, {}, DVec3(100.0, 0.0, 0.0))).handle;
    const Handle planet = set.Insert(Obj(Kind::Planet, 1, 0.0, star, DVec3(0.0, 10.0, 0.0))).handle;
    const Handle moon   = set.Insert(Obj(Kind::Moon, 1, 0.0, planet, DVec3(0.0, 0.0, 1.0))).handle;
    const Handle hole   = set.Insert(Obj(Kind::BlackHole, 1, 0.0, moon, DVec3(0.5, 0.0, 0.0))).handle;
    EXPECT_EQ(set.ResolveHierarchy(), 0u);
    EXPECT_EQ(set.Get(moon)->world, DVec3(100.0, 10.0, 1.0));
    EXPECT_EQ(set.Get(hole)->world, DVec3(100.5, 10.0, 1.0));

    set.Get(star)->local = DVec3(-50.0, 0.0, 0.0);
    EXPECT_EQ(set.ResolveHierarchy(), 0u);
    EXPECT_EQ(set.Get(moon)->world, DVec3(-50.0, 10.0, 1.0));

    // The planet goes: the moon and what hangs off it are orphans, culled and counted.
    set.Get(moon)->level = Level::Point;
    set.Remove(planet);
    EXPECT_EQ(set.ResolveHierarchy(), 2u);
    EXPECT_EQ(set.Get(moon)->level, Level::Culled);
    EXPECT_EQ(set.Get(hole)->level, Level::Culled);
    EXPECT_EQ(set.Get(star)->world, DVec3(-50.0, 0.0, 0.0));
}

TEST(UniverseActiveSet, HierarchyCycleIsAnOrphanNotAHang)
{
    ActiveSet set(kSmall);
    const Handle a = set.Insert(Obj(Kind::Planet, 1)).handle;
    const Handle b = set.Insert(Obj(Kind::Planet, 2, 0.0, a)).handle;
    set.Get(a)->parent = b;
    EXPECT_EQ(set.ResolveHierarchy(), 2u);
}

TEST(UniverseActiveSet, TopKMatchesAFullSort)
{
    ActiveSet set;
    std::mt19937_64 rng(3);
    for (uint32_t i = 0; i < 3000; ++i)
        (void) set.Insert(Obj(Kind::Star, i, static_cast<double>(rng() % 500)));   // many ties
    for (uint32_t i = 0; i < 400; ++i)
        set.Remove(set.Find(Id(Kind::Star, i * 7)));

    std::vector<Handle> all;
    set.ForEach(Kind::Star, [&](Handle h, const ActiveObject&) { all.push_back(h); });
    std::sort(all.begin(), all.end(), [&](Handle a, Handle b) {
        const double ra = set.Get(a)->rank, rb = set.Get(b)->rank;
        return ra != rb ? ra > rb : a.slot < b.slot;
    });
    for (const size_t k : {size_t{0}, size_t{1}, size_t{17}, size_t{256}, all.size(), all.size() + 50})
    {
        std::vector<Handle> buf(k + 3);
        const std::span<Handle> top = set.TopK(Kind::Star, k, buf);
        ASSERT_EQ(top.size(), std::min(k, all.size()));
        for (size_t i = 0; i < top.size(); ++i)
            ASSERT_EQ(top[i], all[i]) << k << " " << i;
    }
    // A buffer smaller than k bounds the result.
    std::array<Handle, 5> small{};
    EXPECT_EQ(set.TopK(Kind::Star, 100, small).size(), 5u);
    EXPECT_EQ(small[0], all[0]);
}

TEST(UniverseActiveSet, RankAppliesTheCallersInfluence)
{
    ActiveSet set(kSmall);
    for (uint32_t i = 0; i < 5; ++i)
        (void) set.Insert(Obj(Kind::Star, i, 0.0, {}, DVec3(double(i + 1), 0.0, 0.0)));
    (void) set.Insert(Obj(Kind::BlackHole, 0, 0.0, {}, DVec3(3.0, 0.0, 0.0)));
    set.ResolveHierarchy();
    // Nearer is more influential; a hole counts ten times.
    set.Rank([](const ActiveObject& o, Kind k) { return (k == Kind::BlackHole ? 10.0 : 1.0) / glm::length(o.world); });
    std::array<Handle, 2> top{};
    ASSERT_EQ(set.TopK(Kind::Star, 2, top).size(), 2u);
    EXPECT_EQ(set.Get(top[0])->id, Id(Kind::Star, 0));
    EXPECT_EQ(set.Get(top[1])->id, Id(Kind::Star, 1));
    EXPECT_NEAR(set.Get(set.Find(Id(Kind::BlackHole, 0)))->rank, 10.0 / 3.0, 1e-15);
}

// The same calls give the same handles and the same iteration order.
TEST(UniverseActiveSet, DeterministicOrder)
{
    const auto run = [] {
        ActiveSet set(kSmall);
        std::mt19937 rng(11);
        std::vector<Handle> live;
        for (int step = 0; step < 500; ++step)
        {
            const uint32_t i = rng() % 40;
            if (rng() % 3)
                (void) set.Insert(Obj(Kind::Moon, i, double(rng() % 10)));
            else
                set.Remove(set.Find(Id(Kind::Moon, i)));
        }
        std::vector<std::pair<Handle, uint64_t>> order;
        set.ForEach(Kind::Moon, [&](Handle h, const ActiveObject& o) { order.emplace_back(h, o.id.value); });
        return order;
    };
    EXPECT_EQ(run(), run());
}

// Construction allocates; nothing after it does (insert, evict, remove, find, resolve, rank, TopK).
TEST(UniverseActiveSet, NoAllocationAfterConstruction)
{
    ActiveSet set;
    std::array<Handle, 64> top{};
    const uint64_t before = g_allocations.load();
    for (uint32_t round = 0; round < 3; ++round)
    {
        for (uint32_t i = 0; i < 5000; ++i)
            (void) set.Insert(Obj(Kind::Star, i + round * 5000, double(i % 97)));
        for (uint32_t i = 0; i < 20; ++i)
            (void) set.Insert(Obj(Kind::BlackHole, i + round * 20, double(i)));
        set.ResolveHierarchy();
        set.Rank([](const ActiveObject& o, Kind) { return o.rank + 1.0; });
        (void) set.TopK(Kind::Star, top.size(), top);
        for (uint32_t i = 0; i < 2000; ++i)
            set.Remove(set.Find(Id(Kind::Star, i + round * 5000)));
    }
    const uint64_t after = g_allocations.load();
    EXPECT_EQ(after, before);
    // The counter does see allocations.
    { std::vector<int> probe(100); probe[0] = 1; }
    EXPECT_GT(g_allocations.load(), after);
    EXPECT_GT(set.Size(Kind::Star), 0u);
}
