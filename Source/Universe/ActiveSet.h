#pragma once

// Universe/ActiveSet.h - the bounded set of objects around the camera that are held one by one:
// the nearest stars, their planets and moons, galaxies seen as points, black holes. Pure CPU,
// tested in Tests/TestUniverseActiveSet.cpp.
//
// A plain fixed-capacity store, written for this purpose (no entity library), behind a narrow
// interface (Insert, Remove, Get, Find, ForEach, ResolveHierarchy, Rank, TopK) so a library could
// replace it later without touching the callers.
//
//   * One block per Kind, each a fixed array of small plain ActiveObject structs. Capacity per
//     kind is fixed at construction (kDefaultActiveCapacity); nothing is allocated afterwards,
//     not per insert and not per frame.
//   * Handles are slot index + generation: removing an object bumps its slot's generation, so a
//     handle kept past the removal no longer resolves, even after the slot is reused.
//   * ObjectId -> Handle is an open-addressing hash table (linear probing, backward-shift deletion,
//     no tombstones), sized at construction to at most half full.
//   * When a kind's block is full, Insert evicts that kind's lowest-ranked object (ties: the
//     highest slot, the reverse of TopK's order) if the newcomer ranks strictly above it, and reports what it evicted; otherwise it rejects the
//     newcomer. Rank is whatever influence function the caller last ran Rank() with.
//   * Positions: `local` is relative to the parent (or to the scene's origin for a root, in the
//     scene's world units, hole-relative as the renderer uses). ResolveHierarchy sums them into
//     `world`, parents before children. A child whose parent is gone is an orphan: it is set to
//     Level::Culled and counted, and the caller re-parents or removes it.
//   * Order is deterministic: slots are handed out lowest first from a free list, iteration is by
//     slot, so the same sequence of calls gives the same handles and the same order.
//
// Bulky per-kind data (a black hole's ~65 parameters) stays out of the blocks: the owner keeps a
// parallel array indexed by Handle::slot (App/State/Scene.h does that for the holes).

#include "Universe/LevelSelect.h"
#include "Universe/ObjectId.h"
#include "Utils/Math.h"

#include <array>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace bhr::universe {

struct Handle
{
    uint32_t slot       = 0;
    uint32_t generation = 0;       // 0 = no object (live generations start at 1)
    Kind     kind       = Kind::Star;

    [[nodiscard]] constexpr bool Valid() const { return generation != 0; }
    constexpr bool operator==(const Handle&) const = default;
};

// Kepler elements around the parent. A placeholder: nothing moves objects along orbits yet.
struct OrbitElements
{
    double semiMajor     = 0.0;     // world units
    double eccentricity  = 0.0;
    double inclination   = 0.0;     // radians
    double ascendingNode = 0.0;
    double periapsisArg  = 0.0;
    double meanAnomaly0  = 0.0;     // at epoch
};

struct ActiveObject
{
    ObjectId      id;
    Handle        parent;           // invalid = a root
    DVec3         local{0.0};       // from the parent (or the scene origin), world units
    DVec3         world{0.0};       // resolved by ResolveHierarchy
    double        mass   = 0.0;     // world units of mass (the hole's M = its length unit)
    double        radius = 0.0;     // world units
    OrbitElements orbit;
    Level         level  = Level::Culled;
    double        rank   = 0.0;     // influence, from Rank(); higher is kept
};

struct ActiveSetCapacity
{
    std::array<uint32_t, kKindCount> perKind{};
    [[nodiscard]] constexpr uint32_t operator[](Kind k) const { return perKind[static_cast<size_t>(k)]; }
};

//                                              Star  Planet  Moon  GalaxyPoint  BlackHole
constexpr ActiveSetCapacity kDefaultActiveCapacity{{4096, 1024, 1024, 4096, 16}};

enum class InsertStatus { Inserted, Existing, Evicted, Rejected };

struct InsertResult
{
    InsertStatus status = InsertStatus::Rejected;
    Handle       handle;            // the object's (Inserted, Evicted, Existing); invalid when Rejected
    ObjectId     evicted;           // Evicted: the object that made room
};

class ActiveSet
{
public:
    explicit ActiveSet(const ActiveSetCapacity& capacity = kDefaultActiveCapacity);

    // Adds `object` (its id must be valid and of `KindOf(object.id)`). An id already present
    // returns that object's handle (Existing) and leaves it unchanged.
    [[nodiscard]] InsertResult Insert(const ActiveObject& object);
    // False when the handle is stale.
    bool Remove(Handle h);
    void Clear();

    [[nodiscard]] ActiveObject*       Get(Handle h);
    [[nodiscard]] const ActiveObject* Get(Handle h) const;
    [[nodiscard]] Handle              Find(ObjectId id) const;     // invalid when absent

    [[nodiscard]] uint32_t Size(Kind k) const { return Blk(k).count; }
    [[nodiscard]] uint32_t Capacity(Kind k) const { return Blk(k).capacity; }

    // fn(Handle, ActiveObject&) for every live object of kind `k`, by slot.
    template <class Fn> void ForEach(Kind k, Fn&& fn);
    template <class Fn> void ForEach(Kind k, Fn&& fn) const;

    // world = parent's world + local, parents first. Returns the number of orphans (Culled).
    uint32_t ResolveHierarchy();

    // rank = influence(const ActiveObject&, Kind) for every live object.
    template <class Influence> void Rank(Influence&& influence);

    // The (up to) min(k, out.size()) highest-ranked objects of `kind` into `out`, highest first
    // (ties: lowest slot). Returns the filled part. No allocation.
    std::span<Handle> TopK(Kind kind, size_t k, std::span<Handle> out) const;

private:
    struct Block
    {
        uint32_t                  capacity = 0;
        uint32_t                  count    = 0;
        std::vector<ActiveObject> objects;
        std::vector<uint32_t>     generation;   // even while dead; bumped on removal
        std::vector<uint8_t>      alive;
        std::vector<uint32_t>     freeList;     // a stack, lowest slot on top
        uint32_t                  freeTop  = 0;
        std::vector<uint32_t>     resolved;     // ResolveHierarchy's pass number per slot
    };
    struct TableSlot
    {
        uint64_t key = 0;           // ObjectId::value; 0 = empty
        Handle   handle;
    };

    [[nodiscard]] Block&       Blk(Kind k)       { return m_blocks[static_cast<size_t>(k)]; }
    [[nodiscard]] const Block& Blk(Kind k) const { return m_blocks[static_cast<size_t>(k)]; }
    [[nodiscard]] size_t       Home(uint64_t key) const;
    void   TableInsert(uint64_t key, Handle h);
    void   TableErase(uint64_t key);
    bool   ResolveOne(Handle h);
    [[nodiscard]] Handle LowestRanked(Kind k) const;

    std::array<Block, kKindCount> m_blocks;
    std::vector<TableSlot>        m_table;      // power of two
    uint32_t                      m_tableShift = 64;
    uint32_t                      m_pass = 0;
};

// ---------------------------------------------------------------------------------------------

template <class Fn> void ActiveSet::ForEach(Kind k, Fn&& fn)
{
    Block& b = Blk(k);
    for (uint32_t s = 0; s < b.capacity; ++s)
        if (b.alive[s])
            fn(Handle{s, b.generation[s], k}, b.objects[s]);
}

template <class Fn> void ActiveSet::ForEach(Kind k, Fn&& fn) const
{
    const Block& b = Blk(k);
    for (uint32_t s = 0; s < b.capacity; ++s)
        if (b.alive[s])
            fn(Handle{s, b.generation[s], k}, b.objects[s]);
}

template <class Influence> void ActiveSet::Rank(Influence&& influence)
{
    for (int k = 0; k < kKindCount; ++k)
        ForEach(static_cast<Kind>(k), [&](Handle, ActiveObject& o) { o.rank = influence(std::as_const(o), static_cast<Kind>(k)); });
}

} // namespace bhr::universe
