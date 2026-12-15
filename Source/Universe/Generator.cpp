#include "Universe/Generator.h"

#include <algorithm>
#include <cmath>

namespace bhr::universe {

namespace {

// ---- A stateless seeded generator: splitmix64 ----

uint64_t Mix(uint64_t x)
{
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

uint64_t Hash(uint64_t seed, int64_t a, int64_t b, int64_t c, uint64_t d = 0)
{
    uint64_t h = Mix(seed);
    h = Mix(h ^ static_cast<uint64_t>(a));
    h = Mix(h ^ static_cast<uint64_t>(b));
    h = Mix(h ^ static_cast<uint64_t>(c));
    h = Mix(h ^ d);
    return h;
}

struct Rng
{
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed) {}
    uint64_t Next() { s += 0x9e3779b97f4a7c15ull; return Mix(s); }
    double   U()    { return static_cast<double>(Next() >> 11) * (1.0 / 9007199254740992.0); }   // [0, 1)
    double   Normal()
    {
        const double u1 = 1.0 - U();                 // (0, 1]
        const double u2 = U();
        return std::sqrt(-2.0 * std::log(u1)) * std::cos(6.283185307179586 * u2);
    }
};

// Poisson count: Knuth below 30, a rounded normal above (the error is far below the noise).
uint32_t Poisson(Rng& r, double lambda)
{
    if (lambda <= 0.0)
        return 0;
    if (lambda < 30.0)
    {
        const double L = std::exp(-lambda);
        uint32_t k = 0;
        double p = 1.0;
        do { ++k; p *= r.U(); } while (p > L);
        return k - 1;
    }
    const double n = std::floor(lambda + std::sqrt(lambda) * r.Normal() + 0.5);
    return n > 0.0 ? static_cast<uint32_t>(n) : 0u;
}

int64_t FloorDiv(int64_t a, int64_t b)
{
    int64_t q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0)))
        --q;
    return q;
}

// ---- The star population: Shaders/FlatSpace/Starfield.hlsli, kSfL / kSfN / kSfT ... ----

constexpr int kBands = 14;
constexpr double kL[kBands]       = {1.6e-3, 6.4e-3, 0.025, 0.1, 0.4, 1.6, 6.4, 25.0, 100.0, 400.0,
                                     1600.0, 6400.0, 25600.0, 1.0e5};
constexpr double kN[kBands]       = {0.02, 0.02, 0.015, 0.008, 0.004, 0.002, 6e-4, 1.5e-4, 6e-5, 1.5e-5,
                                     3e-6, 5e-7, 1e-7, 3e-8};
constexpr double kT[kBands]       = {2900.0, 3100.0, 3400.0, 3800.0, 4700.0, 6000.0, 7500.0, 9500.0,
                                     12000.0, 15000.0, 19000.0, 24000.0, 30000.0, 35000.0};
constexpr double kGiant[kBands]   = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.3, 0.6, 0.5, 0.3, 0.3, 0.3, 0.3};
constexpr double kGiantT[kBands]  = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 4800.0, 4500.0, 4200.0,
                                     4000.0, 3800.0, 3600.0, 3500.0};

constexpr double BandSum()
{
    double s = 0.0;
    for (double n : kN) s += n;
    return s;
}
constexpr double kBandSum = BandSum();

// The galaxy's shape relative to the Sun's neighbourhood (1 there), in the frame where the
// Milky Way's centre is the origin and the disk the xy plane (Starfield.hlsli SfGalaxy).
double DiskShape(double x, double y, double z)
{
    const double R0 = kSunRadiusPc, Z0 = kSunHeightPc;
    const double r  = std::sqrt(x * x + y * y);
    const double rs = std::sqrt(x * x + y * y + z * z);
    const double az = std::abs(z);

    const double edge  = 1.0 / (1.0 + std::exp((r - 15000.0) / 600.0));
    const double thin  = std::exp(-(r - R0) / 2600.0) * std::exp(-(az - Z0) / 300.0);
    const double thick = 0.12 * std::exp(-(r - R0) / 3600.0) * std::exp(-(az - Z0) / 900.0);
    const double bulge = 400.0 * std::exp(-std::pow(rs / 700.0, 1.5));
    return (thin + thick) * edge / 1.12 + bulge;
}

// A cored profile with a soft edge at the galaxy's radius.
double EllipticalShape(const Galaxy& g, const DVec3& x)
{
    const double q = std::max(g.flattening, 0.1);
    const double m = std::sqrt(x.x * x.x + x.y * x.y + (x.z / q) * (x.z / q));
    const double a = g.radiusPc / 5.0;
    const double t = m / a;
    const double edge = 1.0 / (1.0 + std::exp((m - g.radiusPc) / (0.05 * g.radiusPc)));
    return 15.0 * std::pow(1.0 + t * t, -1.5) * edge;
}

} // namespace

Galaxy MilkyWay()
{
    Galaxy g;
    g.seed       = Mix(0x4d494c4b59574159ull);       // "MILKYWAY"
    g.cell       = Cell{};
    g.index      = 0;
    g.centre     = CellPos{};
    g.type       = GalaxyType::Disk;
    g.radiusPc   = kMilkyWayRadiusPc;
    g.spinAxis   = glm::normalize(DVec3(0.119952, 0.419832, 0.899640));   // SkyPole(): the galactic pole
    // The Sun is at +x in the model frame, so x points away from the galactic centre:
    // -SkyCentre() of Shaders/FlatSpace/SkyModel.hlsli.
    g.xAxis      = glm::normalize(DVec3(0.906949, 0.322237, -0.271304));
    g.flattening = 1.0;
    g.densityMul = 1.0;
    g.milkyWay   = true;
    return g;
}

glm::dmat3 GalaxyToTier(const Galaxy& g)
{
    const DVec3 z = glm::normalize(g.spinAxis);
    const DVec3 x = glm::normalize(g.xAxis - glm::dot(g.xAxis, z) * z);   // exactly perpendicular
    const DVec3 y = glm::cross(z, x);
    return glm::dmat3(x, y, z);
}

std::vector<Galaxy> GalaxiesInCell(uint64_t worldSeed, const Cell& cell)
{
    std::vector<Galaxy> out;
    const bool origin = cell == Cell{};
    if (origin)
        out.push_back(MilkyWay());

    Rng count(Hash(worldSeed, cell.x, cell.y, cell.z, 0x67616c63ull));   // "galc"
    const uint32_t n = Poisson(count, kGalaxiesPerMpc3);                 // 1 Mpc^3 per cell

    for (uint32_t i = 0; i < n; ++i)
    {
        const uint32_t index = i + (origin ? 1u : 0u);
        // Each galaxy draws from its own stream, so dropping one never shifts the others.
        Rng r(Hash(worldSeed, cell.x, cell.y, cell.z, 0x67616c00ull + index));

        Galaxy g;
        g.cell   = cell;
        g.index  = index;
        g.seed   = Hash(worldSeed, cell.x, cell.y, cell.z, 0x73746172ull + index);   // "star"
        g.centre = CellPos{cell, DVec3(r.U() - 0.5, r.U() - 0.5, r.U() - 0.5)};
        g.type   = r.U() < 0.7 ? GalaxyType::Disk : GalaxyType::Elliptical;
        const double median = g.type == GalaxyType::Disk ? 15000.0 : 10000.0;
        g.radiusPc   = std::clamp(median * std::exp(0.4 * r.Normal()), 3000.0, 60000.0);
        const double z   = 2.0 * r.U() - 1.0;
        const double phi = 6.283185307179586 * r.U();
        const double s   = std::sqrt(std::max(1.0 - z * z, 0.0));
        g.spinAxis   = DVec3(s * std::cos(phi), s * std::sin(phi), z);
        {
            // Any axis perpendicular to the spin, picked the same way every time.
            const DVec3 t = std::abs(z) < 0.9 ? DVec3(0.0, 0.0, 1.0) : DVec3(1.0, 0.0, 0.0);
            g.xAxis = glm::normalize(glm::cross(t, g.spinAxis));
        }
        g.flattening = g.type == GalaxyType::Elliptical ? 0.5 + 0.5 * r.U() : 1.0;
        g.densityMul = std::clamp(std::exp(0.5 * r.Normal()), 0.25, 3.0);

        // Not on top of the Milky Way.
        if (origin && Distance(g.centre, CellPos{}, kUniverseGrid) < 0.1)
            continue;
        out.push_back(g);
    }
    return out;
}

double StarDensity(const Galaxy& g, const DVec3& x)
{
    double shape;
    if (g.type == GalaxyType::Disk)
    {
        const double s = g.radiusPc / kMilkyWayRadiusPc;       // the Milky Way's shape, scaled
        shape = DiskShape(x.x / s, x.y / s, x.z / s);
    }
    else
        shape = EllipticalShape(g, x);

    const double n    = kLocalStarDensity * g.densityMul * shape;
    const double cap  = static_cast<double>(kMaxStarsPerCell) / (kStarCellPc * kStarCellPc * kStarCellPc);
    return std::min(n, cap);
}

std::vector<Star> StarsInCell(const Galaxy& g, const Cell& fine)
{
    std::vector<Star> out;
    const DVec3 centre(static_cast<double>(fine.x) * kStarCellPc,
                       static_cast<double>(fine.y) * kStarCellPc,
                       static_cast<double>(fine.z) * kStarCellPc);
    const double volume = kStarCellPc * kStarCellPc * kStarCellPc;
    const double lambda = StarDensity(g, centre) * volume;
    if (lambda < 1e-6)
        return out;

    Rng r(Hash(g.seed, fine.x, fine.y, fine.z, 0x73636c6cull));         // "scll"
    const uint32_t n = std::min(Poisson(r, lambda), kMaxStarsPerCell);
    out.reserve(n);

    for (uint32_t k = 0; k < n; ++k)
    {
        Star s;
        s.id   = Hash(g.seed, fine.x, fine.y, fine.z, 0x1000000ull + k);
        s.cell = fine;
        s.off  = DVec3((r.U() - 0.5) * kStarCellPc, (r.U() - 0.5) * kStarCellPc, (r.U() - 0.5) * kStarCellPc);

        // The band by its share of the stars, then a luminosity within it (the bands are a
        // factor 4 wide) and a temperature.
        double pick = r.U() * kBandSum;
        int band = kBands - 1;
        for (int b = 0; b < kBands; ++b)
        {
            if (pick < kN[b]) { band = b; break; }
            pick -= kN[b];
        }
        const double L = kL[band] * std::pow(4.0, r.U() - 0.5);
        const bool giant = r.U() < kGiant[band];
        const double T = (giant ? kGiantT[band] : kT[band]) * (0.95 + 0.1 * r.U());
        const double ratio = 5772.0 / T;

        s.luminositySolar = static_cast<float>(L);
        s.temperatureK    = static_cast<float>(T);
        s.radiusSolar     = static_cast<float>(std::sqrt(L) * ratio * ratio);
        s.massSolar       = static_cast<float>(std::clamp(std::pow(L, 1.0 / 3.5), 0.08, 100.0));
        out.push_back(s);
    }
    return out;
}

CellPos Regrid(const CellPos& p, const Grid& from, const Grid& to)
{
    const int64_t a = std::llround(from.cell);
    const int64_t b = std::llround(to.cell);
    auto axis = [&](int64_t c, double off, int64_t& oc, double& oo)
    {
        const int64_t total = c * a;                       // exact: the cell's start, in whole units
        const int64_t C     = FloorDiv(total + b / 2, b);
        oc = C;
        oo = off + static_cast<double>(total - C * b);
    };
    CellPos q;
    axis(p.cell.x, p.off.x, q.cell.x, q.off.x);
    axis(p.cell.y, p.off.y, q.cell.y, q.off.y);
    axis(p.cell.z, p.off.z, q.cell.z, q.off.z);
    return Normalize(q, to);
}

CellPos StarGalaxyPos(const Star& s)
{
    return Regrid(CellPos{s.cell, s.off}, kStarGrid, kGalaxyGrid);
}

} // namespace bhr::universe
