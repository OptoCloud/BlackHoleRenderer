#pragma once

// Universe/Generator.h - the seeded universe: which galaxies are in a universe cell, and which
// stars are in a fine cell of a galaxy. Pure CPU, no state: a cell always gives the same
// answer for the same seed, whatever order cells are asked for in, so nothing is stored and
// anything that despawns can be regenerated. Tested in Tests/TestUniverseGenerator.cpp.
//
//   Universe cells (1 Mpc, Universe/Coords.h)  ->  galaxies: disk or elliptical, position,
//                                                   size, orientation, a seed of their own
//   Fine cells (10 pc) of a galaxy             ->  stars: position, luminosity, temperature,
//                                                   radius, from the same luminosity function
//                                                   as Shaders/FlatSpace/Starfield.hlsli
//
// The Milky Way is not generated: it is fixed (MilkyWay()), at the origin of the universe, and
// its density is that of the shader's starfield (SfGalaxy), so the stars drawn one by one and
// the statistical sky agree. Other disk galaxies use the same shape scaled to their radius.
//
// The galaxy's model frame: origin at its centre, the disk in the xy plane, spin along +z.
// `spinAxis` and `xAxis` are that frame's z and x in the universe frame: the tiers (Coords.h)
// work in universe-aligned axes, and everything generated here in the model frame is rotated by
// GalaxyToTier to get there (and back by its transpose).
// A star cell holds at most kMaxStarsPerCell: in the densest cores the density is clipped.

#include "Universe/Coords.h"

#include <cstdint>
#include <vector>

namespace bhr::universe {

enum class GalaxyType { Disk, Elliptical };

struct Galaxy
{
    uint64_t   seed       = 0;       // for its stars; unique per galaxy
    Cell       cell;                 // the universe cell it lies in
    uint32_t   index      = 0;       // within that cell (0 = the Milky Way at cell 0,0,0)
    CellPos    centre;               // universe frame (Mpc)
    GalaxyType type       = GalaxyType::Disk;
    double     radiusPc   = 15000.0; // where the stars end
    DVec3      spinAxis{0.0, 0.0, 1.0};
    DVec3      xAxis{1.0, 0.0, 0.0}; // the model frame's x in the universe frame (the Sun's direction, for the Milky Way)
    double     flattening = 1.0;     // elliptical only: the axis ratio z/xy in (0, 1]
    double     densityMul = 1.0;     // star density relative to the Sun's neighbourhood scale
    bool       milkyWay   = false;
};

struct Star
{
    uint64_t id          = 0;        // unique: the galaxy's seed, the fine cell, the index
    Cell     cell;                   // the fine cell (10 pc) in the galaxy frame
    DVec3    off{0.0};               // pc from the fine cell's centre, within +-5
    float    luminositySolar = 1.0f;
    float    temperatureK    = 5772.0f;
    float    radiusSolar     = 1.0f;
    float    massSolar       = 1.0f; // main-sequence estimate, a placeholder for giants
};

constexpr double   kStarCellPc         = 10.0;
constexpr Grid     kStarGrid{kStarCellPc};
constexpr uint32_t kMaxStarsPerCell    = 2048;
constexpr double   kGalaxiesPerMpc3    = 0.05;
constexpr double   kMilkyWayRadiusPc   = 15000.0;
constexpr double   kSunRadiusPc        = 8200.0;     // the Sun's distance from the Milky Way's centre
constexpr double   kSunHeightPc        = 20.0;       // and its height above the plane
constexpr double   kLocalStarDensity   = 0.0698;     // stars per pc^3 near the Sun (sum of the bands)

// The Milky Way: a fixed disk galaxy at the universe's origin.
Galaxy MilkyWay();

// The rotation taking model-frame vectors to the universe-aligned tier frame: its columns are
// the model x, y and z axes (y = z cross x, right-handed).
glm::dmat3 GalaxyToTier(const Galaxy& g);

// The galaxies of one universe cell, in a stable order. Cell (0,0,0) starts with the Milky Way.
std::vector<Galaxy> GalaxiesInCell(uint64_t worldSeed, const Cell& cell);

// Star density in stars per pc^3 at `x` (pc, galaxy frame), clipped to what a fine cell can hold.
double StarDensity(const Galaxy& g, const DVec3& x);

// The stars of one fine cell of the galaxy, in a stable order.
std::vector<Star> StarsInCell(const Galaxy& g, const Cell& fineCell);

// A star's position in the galaxy grid (1 kpc cells, exact), for use as a StarAnchor.
CellPos StarGalaxyPos(const Star& s);

// The same position in a finer or coarser grid whose cell is a whole number of pc.
CellPos Regrid(const CellPos& p, const Grid& from, const Grid& to);

} // namespace bhr::universe
