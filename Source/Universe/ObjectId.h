#pragma once

// Universe/ObjectId.h - a stable 64-bit name for every generated object. Pure CPU, tested in
// Tests/TestUniverseObjectId.cpp.
//
// An object is generated on demand from where it lives (Generator.h): the tier whose grid it is
// in, the cell, its index within the cell, and the frame that grid belongs to (a galaxy's seed for
// its stars, the parent's id for a planet or a moon, 0 for the universe grid). The id is a hash of
// exactly those, so the same object gets the same id every run, in any order, on every platform:
// integer arithmetic only (splitmix64, as Generator.cpp), no floating point, no libm.
//
// Layout: the top 4 bits hold the kind plus one (so a valid id is never 0 and the kind can be read
// back), the low 60 bits the hash. Two different objects collide with probability about n^2 / 2^61
// (1e-6 for a million objects); the active set (ActiveSet.h) tolerates a collision by treating the
// newcomer as the same object, so nothing breaks, one of the two just is not shown.

#include "Universe/Coords.h"

#include <cstdint>
#include <optional>

namespace bhr::universe {

// What an object is. The order is the ActiveSet's block order; Count is not a kind.
enum class Kind : uint8_t { Star, Planet, Moon, GalaxyPoint, BlackHole, Count };

constexpr int kKindCount = static_cast<int>(Kind::Count);

struct ObjectId
{
    uint64_t value = 0;     // 0 = no object

    [[nodiscard]] constexpr bool Valid() const { return value != 0; }
    constexpr bool operator==(const ObjectId&) const = default;
};

namespace detail {

constexpr int      kIdKindShift = 60;
constexpr uint64_t kIdHashMask  = (uint64_t{1} << kIdKindShift) - 1;

[[nodiscard]] constexpr uint64_t IdMix(uint64_t x)
{
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

// Convert already mixed bits without taking an extra RNG step.
[[nodiscard]] constexpr double UnitFromBits(uint64_t bits)
{
    return static_cast<double>(bits >> 11) * 0x1.0p-53;
}

[[nodiscard]] constexpr double UnitFromKey(uint64_t key)
{
    return UnitFromBits(IdMix(key));
}

// A per-kind constant folded into the hash, so a star and a planet with the same tier, cell and
// index still differ in their hash bits (not only in the kind bits).
[[nodiscard]] constexpr uint64_t KindSalt(Kind k)
{
    switch (k)
    {
    case Kind::Star:        return 0x53544152'00000001ull;   // "STAR"
    case Kind::Planet:      return 0x504c4e54'00000002ull;   // "PLNT"
    case Kind::Moon:        return 0x4d4f4f4e'00000003ull;   // "MOON"
    case Kind::GalaxyPoint: return 0x47414c58'00000004ull;   // "GALX"
    case Kind::BlackHole:   return 0x484f4c45'00000005ull;   // "HOLE"
    case Kind::Count:       break;
    }
    return 0;
}

} // namespace detail

// The id of the object `index` in `cell` of the `tier` grid of frame `scope` (a galaxy's seed, a
// parent object's id value, or 0 for the universe grid). Pure: same inputs, same id, everywhere.
[[nodiscard]] constexpr ObjectId MakeObjectId(Kind kind, Tier tier, const Cell& cell, uint32_t index, uint64_t scope = 0)
{
    using detail::IdMix;
    uint64_t h = IdMix(scope ^ detail::KindSalt(kind));
    h = IdMix(h ^ static_cast<uint64_t>(tier));
    h = IdMix(h ^ static_cast<uint64_t>(cell.x));
    h = IdMix(h ^ static_cast<uint64_t>(cell.y));
    h = IdMix(h ^ static_cast<uint64_t>(cell.z));
    h = IdMix(h ^ index);
    const uint64_t k = static_cast<uint64_t>(kind) + 1;
    return ObjectId{(k << detail::kIdKindShift) | (h & detail::kIdHashMask)};
}

// The kind an id was made for; nullopt for 0 or a value no MakeObjectId returns.
[[nodiscard]] constexpr std::optional<Kind> KindOf(ObjectId id)
{
    const uint64_t k = id.value >> detail::kIdKindShift;
    if (k == 0 || k > static_cast<uint64_t>(kKindCount))
        return std::nullopt;
    return static_cast<Kind>(k - 1);
}

// A short readable name, for logs and the GUI ("Star", "BlackHole", ...).
[[nodiscard]] const char* KindName(Kind k);

} // namespace bhr::universe
