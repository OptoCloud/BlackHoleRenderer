#include "Universe/ActiveSet.h"

#include <algorithm>
#include <bit>

namespace bhr::universe {

namespace {

constexpr int kMaxDepth = 16;   // hierarchy depth ResolveHierarchy follows (a cycle stops here)

// Higher rank first, then lower slot: the order TopK reports and eviction reverses.
struct RankOrder
{
    const ActiveSet* set;
    bool operator()(Handle a, Handle b) const
    {
        const double ra = set->Get(a)->rank, rb = set->Get(b)->rank;
        if (ra != rb)
            return ra > rb;
        return a.slot < b.slot;
    }
};

} // namespace

ActiveSet::ActiveSet(const ActiveSetCapacity& capacity)
{
    uint64_t total = 0;
    for (int k = 0; k < kKindCount; ++k)
    {
        Block& b   = m_blocks[k];
        b.capacity = capacity.perKind[k];
        b.objects.assign(b.capacity, ActiveObject{});
        b.generation.assign(b.capacity, 1u);
        b.alive.assign(b.capacity, 0);
        b.resolved.assign(b.capacity, 0u);
        b.freeList.resize(b.capacity);
        total += b.capacity;
    }
    // At most half full: linear probing stays short.
    const uint64_t slots = std::bit_ceil(std::max<uint64_t>(2 * total, 16));
    m_table.assign(slots, TableSlot{});
    m_tableShift = 64u - static_cast<uint32_t>(std::countr_zero(slots));
    Clear();
}

void ActiveSet::Clear()
{
    for (Block& b : m_blocks)
    {
        for (uint32_t s = 0; s < b.capacity; ++s)
        {
            if (b.alive[s])
                ++b.generation[s];
            b.alive[s]    = 0;
            b.freeList[s] = b.capacity - 1 - s;     // top of the stack (the end) is slot 0
        }
        b.freeTop = b.capacity;
        b.count   = 0;
    }
    std::fill(m_table.begin(), m_table.end(), TableSlot{});
}

size_t ActiveSet::Home(uint64_t key) const
{
    // Fibonacci hashing: the id is a hash already, this only spreads it over the table's bits.
    return static_cast<size_t>((key * 0x9e3779b97f4a7c15ull) >> m_tableShift);
}

void ActiveSet::TableInsert(uint64_t key, Handle h)
{
    const size_t mask = m_table.size() - 1;
    for (size_t i = Home(key);; i = (i + 1) & mask)
        if (m_table[i].key == 0 || m_table[i].key == key)
        {
            m_table[i] = TableSlot{key, h};
            return;
        }
}

void ActiveSet::TableErase(uint64_t key)
{
    const size_t mask = m_table.size() - 1;
    size_t i = Home(key);
    while (m_table[i].key != key)
    {
        if (m_table[i].key == 0)
            return;
        i = (i + 1) & mask;
    }
    // Backward-shift deletion: move later members of the run into the hole when their home
    // allows it, so lookups never need tombstones.
    for (size_t j = (i + 1) & mask; m_table[j].key != 0; j = (j + 1) & mask)
    {
        const size_t home = Home(m_table[j].key);
        // j may move to i when i lies cyclically in [home, j).
        const bool movable = (i <= j) ? (home <= i || home > j) : (home <= i && home > j);
        if (movable)
        {
            m_table[i] = m_table[j];
            i = j;
        }
    }
    m_table[i] = TableSlot{};
}

Handle ActiveSet::Find(ObjectId id) const
{
    if (!id.Valid())
        return {};
    const size_t mask = m_table.size() - 1;
    for (size_t i = Home(id.value);; i = (i + 1) & mask)
    {
        if (m_table[i].key == id.value)
            return m_table[i].handle;
        if (m_table[i].key == 0)
            return {};
    }
}

ActiveObject* ActiveSet::Get(Handle h)
{
    return const_cast<ActiveObject*>(std::as_const(*this).Get(h));
}

const ActiveObject* ActiveSet::Get(Handle h) const
{
    if (!h.Valid() || static_cast<int>(h.kind) >= kKindCount)
        return nullptr;
    const Block& b = Blk(h.kind);
    if (h.slot >= b.capacity || !b.alive[h.slot] || b.generation[h.slot] != h.generation)
        return nullptr;
    return &b.objects[h.slot];
}

Handle ActiveSet::LowestRanked(Kind k) const
{
    Handle low;
    ForEach(k, [&](Handle h, const ActiveObject&) {
        if (!low.Valid() || RankOrder{this}(low, h))
            low = h;
    });
    return low;
}

InsertResult ActiveSet::Insert(const ActiveObject& object)
{
    const auto kind = KindOf(object.id);
    if (!kind)
        return {};
    if (const Handle existing = Find(object.id); existing.Valid())
        return {InsertStatus::Existing, existing, {}};

    Block& b = Blk(*kind);
    InsertResult r{InsertStatus::Inserted, {}, {}};
    if (b.freeTop == 0)
    {
        const Handle low = LowestRanked(*kind);
        if (!low.Valid() || !(object.rank > Get(low)->rank))
            return {};                              // Rejected: it ranks no higher than what is held
        r.status  = InsertStatus::Evicted;
        r.evicted = Get(low)->id;
        Remove(low);
    }
    const uint32_t s = b.freeList[--b.freeTop];
    b.objects[s] = object;
    b.alive[s]   = 1;
    ++b.count;
    r.handle = Handle{s, b.generation[s], *kind};
    TableInsert(object.id.value, r.handle);
    return r;
}

bool ActiveSet::Remove(Handle h)
{
    const ActiveObject* o = Get(h);
    if (!o)
        return false;
    TableErase(o->id.value);
    Block& b = Blk(h.kind);
    b.alive[h.slot] = 0;
    ++b.generation[h.slot];
    if (b.generation[h.slot] == 0)                  // wrapped: 0 means "no object"
        b.generation[h.slot] = 1;
    b.freeList[b.freeTop++] = h.slot;
    --b.count;
    return true;
}

// Resolves h after its ancestors. False when an ancestor is gone (or the chain is too deep).
bool ActiveSet::ResolveOne(Handle h)
{
    std::array<Handle, kMaxDepth> chain{};
    int n = 0;
    for (Handle c = h; c.Valid() && n < kMaxDepth; )
    {
        ActiveObject* o = Get(c);
        if (!o)
            return false;                           // an ancestor is gone
        Block& b = Blk(c.kind);
        if (b.resolved[c.slot] == m_pass)
            break;                                  // resolved this pass: its world is good
        chain[n++] = c;
        c = o->parent;
        if (n == kMaxDepth && c.Valid())
            return false;
    }
    for (int i = n - 1; i >= 0; --i)
    {
        ActiveObject* o = Get(chain[i]);
        const ActiveObject* p = Get(o->parent);
        o->world = p ? p->world + o->local : o->local;
        Blk(chain[i].kind).resolved[chain[i].slot] = m_pass;
    }
    return true;
}

uint32_t ActiveSet::ResolveHierarchy()
{
    if (++m_pass == 0)
    {
        for (Block& b : m_blocks)
            std::fill(b.resolved.begin(), b.resolved.end(), 0u);
        m_pass = 1;
    }
    uint32_t orphans = 0;
    for (int k = 0; k < kKindCount; ++k)
        ForEach(static_cast<Kind>(k), [&](Handle h, ActiveObject& o) {
            if (!ResolveOne(h))
            {
                o.level = Level::Culled;
                ++orphans;
            }
        });
    return orphans;
}

std::span<Handle> ActiveSet::TopK(Kind kind, size_t k, std::span<Handle> out) const
{
    const size_t n = std::min(k, out.size());
    if (n == 0)
        return out.first(0);
    // A heap of the n best so far, worst on top.
    const RankOrder better{this};
    size_t filled = 0;
    ForEach(kind, [&](Handle h, const ActiveObject&) {
        if (filled < n)
        {
            out[filled++] = h;
            std::push_heap(out.begin(), out.begin() + filled, better);
        }
        else if (better(h, out[0]))
        {
            std::pop_heap(out.begin(), out.begin() + n, better);
            out[n - 1] = h;
            std::push_heap(out.begin(), out.begin() + n, better);
        }
    });
    std::sort_heap(out.begin(), out.begin() + filled, better);
    return out.first(filled);
}

} // namespace bhr::universe
