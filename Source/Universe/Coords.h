#pragma once

// Universe/Coords.h - tiered coordinates. Pure maths, no GPU or GUI, so it is unit-tested
// (Tests/TestUniverseCoords.cpp).
//
// One XYZ cannot span a 1 AU orbit and the gap between galaxies: a double has 15 digits, and
// the camera must stay exact whatever the distance. So a position lives in the tier it is
// currently in, and only adjacent tiers convert between each other:
//
//   Universe  the camera between galaxies.    CellPos, cells of 1 Mpc,   offsets in Mpc
//   Galaxy    the camera inside one galaxy.   CellPos, cells of 1 kpc,   offsets in pc,
//             from the galaxy's centre
//   System    the camera near one star.       DVec3 in AU from that star (a few thousand AU
//             at most: a double holds that to 0.03 mm at 1 AU, 0.15 mm at 5 AU, 3 cm at 1000 AU)
//   Body      the camera on or near a planet  DVec3 in metres from the body's centre. A double
//             or moon.                        resolves ~1 nm at an Earth radius: enough to walk
//                                             around in. This tier exists because the system
//                                             tier cannot do that far from its star.
//
// CellPos is an integer cell plus a double offset inside it (position = cell * size + off,
// the offset kept within half a cell). A far position therefore keeps the precision of its
// offset, and the difference of two nearby positions is exact however far from the origin
// they are: that difference is what the camera-centred renderer hands to the GPU.
// What a double resolves at the far edge of a tier's offset (half a cell):
//   Universe  0.5 Mpc: 1.1e-16 Mpc, about 3400 km
//   Galaxy    500 pc:  5.7e-14 pc, about 1.8 km
//   System    1000 AU: 0.03 m ... Body  an Earth radius: 1 nm
// Each tier is only as exact as its own scale, so anything finer than a tier's spacing is placed
// in the next tier down, relative to its anchor (a star, a planet). A position is never rebuilt
// from a coarser tier once it lives in a finer one.
//
// A velocity is a proper velocity (gamma v, in c) and is the same number in every tier;
// the frames are taken to be at rest relative to each other, so a handoff leaves it alone.
// The galaxies' and stars' own motion is a later addition.

#include "Utils/Math.h"

#include <cmath>
#include <cstdint>

namespace bhr::universe {

constexpr double kMetersPerAu  = 1.495978707e11;
constexpr double kMetersPerPc  = 3.0856775814913673e16;
constexpr double kPcPerMpc     = 1.0e6;
constexpr double kAuPerPc      = kMetersPerPc / kMetersPerAu;   // about 206265

enum class Tier { Universe, Galaxy, System, Body };

// A grid of cubic cells, `cell` long in the tier's own unit.
struct Grid
{
    double cell = 1.0;
};
constexpr Grid kUniverseGrid{1.0};      // Mpc
constexpr Grid kGalaxyGrid{1000.0};     // pc

struct Cell
{
    int64_t x = 0, y = 0, z = 0;
    bool operator==(const Cell&) const = default;
};

// position = cell * grid.cell + off
struct CellPos
{
    Cell  cell;
    DVec3 off{0.0};
};

namespace detail {

// Moves whole cells out of `o` so that it lies in [-cell/2, cell/2).
inline void FixAxis(int64_t& c, double& o, double cell)
{
    const double h = 0.5 * cell;
    const double n = std::floor((o + h) / cell);
    c += static_cast<int64_t>(n);
    o -= n * cell;
    if (o >= h)       { o -= cell; ++c; }      // rounding at the edge
    else if (o < -h)  { o += cell; --c; }
}

} // namespace detail

inline CellPos Normalize(CellPos p, const Grid& g)
{
    detail::FixAxis(p.cell.x, p.off.x, g.cell);
    detail::FixAxis(p.cell.y, p.off.y, g.cell);
    detail::FixAxis(p.cell.z, p.off.z, g.cell);
    return p;
}

// The cell position of a plain vector from the grid's origin (exact to the vector's own
// precision, so only for positions near the origin).
inline CellPos FromVector(const DVec3& v, const Grid& g)
{
    return Normalize(CellPos{Cell{}, v}, g);
}

// `a - b` as a vector. The cell difference is an exact integer, so two positions that are
// close give a small, fully precise vector however far from the origin they are.
inline DVec3 Sub(const CellPos& a, const CellPos& b, const Grid& g)
{
    return DVec3((a.off.x - b.off.x) + static_cast<double>(a.cell.x - b.cell.x) * g.cell,
                 (a.off.y - b.off.y) + static_cast<double>(a.cell.y - b.cell.y) * g.cell,
                 (a.off.z - b.off.z) + static_cast<double>(a.cell.z - b.cell.z) * g.cell);
}

inline CellPos Add(const CellPos& p, const DVec3& d, const Grid& g)
{
    return Normalize(CellPos{p.cell, p.off + d}, g);
}

inline double Distance(const CellPos& a, const CellPos& b, const Grid& g)
{
    return glm::length(Sub(a, b, g));
}

// ---- Handoff between a parent frame and a child frame whose origin is `childOrigin` ----

// The camera's position in the child frame (child units), from its parent CellPos.
inline DVec3 ToChild(const CellPos& p, const CellPos& childOrigin, const Grid& parentGrid, double childPerParent)
{
    return Sub(p, childOrigin, parentGrid) * childPerParent;
}

inline CellPos FromChild(const DVec3& c, const CellPos& childOrigin, const Grid& parentGrid, double childPerParent)
{
    return Add(childOrigin, c / childPerParent, parentGrid);
}

// ---- The camera's location ----

// Which tier the camera is in decides which members mean what:
//   Universe  `universe` is the camera (Mpc).
//   Galaxy    `universe` is the galaxy's centre, `galaxy` the camera from that centre (pc).
//   System    `universe` as in Galaxy, `galaxy` is the star's position from the galaxy's
//             centre (pc), `system` the camera from the star (AU).
//   Body      as in System, but `system` is the body's centre from the star (AU) and `body`
//             the camera from that centre (m). While in this tier `body` is the truth: do not
//             convert it back to the system tier every frame, that would quantise it to the
//             system tier's precision (0.15 mm at 5 AU).
struct Location
{
    Tier    tier = Tier::Universe;
    CellPos universe;
    CellPos galaxy;
    DVec3   system{0.0};
    DVec3   body{0.0};
};

// Universe -> Galaxy. `galaxyCentre` is the galaxy's centre in the universe frame.
inline Location EnterGalaxy(const Location& l, const CellPos& galaxyCentre)
{
    Location o = l;
    const DVec3 pc = ToChild(l.universe, galaxyCentre, kUniverseGrid, kPcPerMpc);
    o.tier     = Tier::Galaxy;
    o.universe = galaxyCentre;
    o.galaxy   = FromVector(pc, kGalaxyGrid);
    return o;
}

// Galaxy -> Universe.
inline Location LeaveGalaxy(const Location& l)
{
    Location o = l;
    const DVec3 pc = Sub(l.galaxy, CellPos{}, kGalaxyGrid);
    o.tier     = Tier::Universe;
    o.universe = FromChild(pc, l.universe, kUniverseGrid, kPcPerMpc);
    o.galaxy   = CellPos{};
    return o;
}

// Galaxy -> System. `star` is the star's position from the galaxy's centre.
inline Location EnterSystem(const Location& l, const CellPos& star)
{
    Location o = l;
    o.tier   = Tier::System;
    o.system = ToChild(l.galaxy, star, kGalaxyGrid, kAuPerPc);
    o.galaxy = star;
    return o;
}

// System -> Galaxy.
inline Location LeaveSystem(const Location& l)
{
    Location o = l;
    o.tier   = Tier::Galaxy;
    o.galaxy = FromChild(l.system, l.galaxy, kGalaxyGrid, kAuPerPc);
    o.system = DVec3(0.0);
    return o;
}

// System -> Body. `bodyCentre` is the body's centre from the star (AU).
inline Location EnterBody(const Location& l, const DVec3& bodyCentre)
{
    Location o = l;
    o.tier   = Tier::Body;
    o.body   = (l.system - bodyCentre) * kMetersPerAu;
    o.system = bodyCentre;
    return o;
}

// Body -> System.
inline Location LeaveBody(const Location& l)
{
    Location o = l;
    o.tier   = Tier::System;
    o.system = l.system + l.body / kMetersPerAu;
    o.body   = DVec3(0.0);
    return o;
}

// Moves the camera by `delta`, in the unit of its tier (Mpc, pc, AU or m).
inline void Move(Location& l, const DVec3& delta)
{
    switch (l.tier)
    {
    case Tier::Universe: l.universe = Add(l.universe, delta, kUniverseGrid); break;
    case Tier::Galaxy:   l.galaxy   = Add(l.galaxy,   delta, kGalaxyGrid);   break;
    case Tier::System:   l.system  += delta;                                  break;
    case Tier::Body:     l.body    += delta;                                  break;
    }
}

} // namespace bhr::universe
