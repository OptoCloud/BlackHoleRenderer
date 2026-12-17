#include "Universe/NearStars.h"
#include "Utils/Format.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace bhr::universe {

int NearStarBin(const DVec3& d, int bins)
{
    const double ax = std::abs(d.x), ay = std::abs(d.y), az = std::abs(d.z);
    int face;
    double u, v, m;
    if (ax >= ay && ax >= az) { face = d.x >= 0.0 ? 0 : 1; m = ax; u = d.y; v = d.z; }
    else if (ay >= az)        { face = d.y >= 0.0 ? 2 : 3; m = ay; u = d.x; v = d.z; }
    else                      { face = d.z >= 0.0 ? 4 : 5; m = az; u = d.x; v = d.y; }
    if (m <= 0.0) return 0;
    const int iu = std::clamp(static_cast<int>(std::floor((u / m * 0.5 + 0.5) * bins)), 0, bins - 1);
    const int iv = std::clamp(static_cast<int>(std::floor((v / m * 0.5 + 0.5) * bins)), 0, bins - 1);
    return face * bins * bins + iv * bins + iu;
}

char SpectralClass(double t)
{
    return t >= 30000.0 ? 'O' : t >= 10000.0 ? 'B' : t >= 7500.0 ? 'A' : t >= 6000.0 ? 'F'
         : t >= 5200.0 ? 'G' : t >= 3700.0 ? 'K' : 'M';
}

std::string StarDesignation(uint64_t id)
{
    uint64_t x = id * 0x9e3779b97f4a7c15ull;
    x ^= x >> 29;
    char buf[16];
    FormatTo(buf, "SP-{:08X}", static_cast<unsigned>(x & 0xffffffffu));
    return buf;
}

std::vector<NearStarInfo> NearStarField::Nearest(const DVec3& cam, const glm::dmat3& m, size_t n) const
{
    std::vector<NearStarInfo> result(std::min(n, m_cache.size()));
    NearestInto(cam, m, result);
    return result;
}

// The cockpit requests eight contacts every frame. Keep just the closest in caller storage.
size_t NearStarField::NearestInto(const DVec3& cam, const glm::dmat3& m, std::span<NearStarInfo> out) const
{
    if (out.empty()) return 0;
    size_t count = 0;
    for (const Cached& c : m_cache)
    {
        const DVec3 offset = c.pos - cam;
        const double distance = glm::length(offset);
        if (count == out.size() && distance >= out.back().distPc) continue;
        if (count < out.size()) ++count;
        size_t i = count - 1;
        while (i && distance < out[i - 1].distPc)
        {
            out[i] = out[i - 1];
            --i;
        }
        out[i] = {c.id, m * offset, distance, c.lum, c.temp, NearStarRadiusPc(c.lum, c.temp), SpectralClass(c.temp)};
    }
    return count;
}

double NearStarRadiusPc(double L, double T)
{
    const double s = 5772.0 / T;
    return 2.2546e-8 * std::sqrt(L) * s * s;
}

size_t NearStarBuffer::StarOffset() const
{
    const size_t words = binStart.size();
    return ((words + 3) / 4) * 16;
}

size_t NearStarBuffer::ByteSize() const
{
    return StarOffset() + static_cast<size_t>(count) * 32;
}

void NearStarBuffer::Write(void* dst) const
{
    auto* p = static_cast<unsigned char*>(dst);
    std::memset(p, 0, StarOffset());
    std::memcpy(p, binStart.data(), binStart.size() * sizeof(uint32_t));
    if (count)
        std::memcpy(p + StarOffset(), stars.data(), static_cast<size_t>(count) * 32);
}

void NearStarField::Build(const Galaxy& g, const DVec3& cam, const glm::dmat3& modelToTier,
                          double radiusPc, int bins, NearStarBuffer& out)
{
    out.bodies = {};
    out.bins = bins;
    out.count = 0;
    out.stars.clear();
    const size_t nb = static_cast<size_t>(6) * bins * bins;
    out.binStart.assign(nb + 2, 0);

    // Beyond the galaxy's own extent (plus the radius) there is nothing to draw. A camera that is
    // not finite gets nothing either, and must not become the cache's centre: every later
    // distance test against it would be false and the cache would never be rebuilt.
    if (!(std::isfinite(cam.x) && std::isfinite(cam.y) && std::isfinite(cam.z))
        || glm::length(cam) > 1.3 * g.radiusPc + 2.0 * radiusPc)
        return;

    // (Re)generate the cache when the camera has left the middle of the cached ball.
    const double slack = 0.5 * radiusPc;
    if (!m_valid || m_cacheSeed != g.seed || m_cacheRadius < radiusPc + slack
        || glm::length(cam - m_cacheCentre) > slack)
    {
        const double R = radiusPc + 2.0 * slack;          // cache ball
        m_cache.clear();
        // A star sits within half a cell of the cell's CENTRE (cell * C), so cell c covers
        // [(c - 0.5) C, (c + 0.5) C): the range is shifted by half a cell, or the cell past the
        // ball's +x/+y/+z end (whose stars reach back inside it) would never be generated.
        const int lo[3] = {static_cast<int>(std::floor((cam.x - R) / kStarCellPc + 0.5)),
                           static_cast<int>(std::floor((cam.y - R) / kStarCellPc + 0.5)),
                           static_cast<int>(std::floor((cam.z - R) / kStarCellPc + 0.5))};
        const int hi[3] = {static_cast<int>(std::floor((cam.x + R) / kStarCellPc + 0.5)),
                           static_cast<int>(std::floor((cam.y + R) / kStarCellPc + 0.5)),
                           static_cast<int>(std::floor((cam.z + R) / kStarCellPc + 0.5))};
        for (int z = lo[2]; z <= hi[2]; ++z)
            for (int y = lo[1]; y <= hi[1]; ++y)
                for (int x = lo[0]; x <= hi[0]; ++x)
                    for (const Star& s : StarsInCell(g, Cell{x, y, z}))
                    {
                        const DVec3 pos = DVec3(double(s.cell.x), double(s.cell.y), double(s.cell.z)) * kStarCellPc + s.off;
                        if (glm::length(pos - cam) <= R)
                            m_cache.push_back({pos, s.luminositySolar, s.temperatureK, s.id, s.massSolar, s.radiusSolar});
                    }
        m_cacheCentre = cam;
        m_cacheRadius = R;
        m_cacheSeed   = g.seed;
        m_valid       = true;
        ++m_rebuilds;
    }

    // The stars within the radius, relative to the camera, in the tier frame, counting-sorted
    // by direction bin.
    struct Item { DVec3 rel; float lum, temp; int bin; };
    std::vector<Item> items;
    items.reserve(m_cache.size() / 2);
    for (const Cached& c : m_cache)
    {
        const DVec3 rel = modelToTier * (c.pos - cam);
        const double d = glm::length(rel);
        if (d > radiusPc || d < 1e-9)
            continue;
        const bool close = NearStarRadiusPc(c.lum, c.temp) / d > kNearStarCloseRad;
        items.push_back({rel, c.lum, c.temp, close ? static_cast<int>(nb) : NearStarBin(rel / d, bins)});
    }
    // Only the closest system needs resolved bodies. Keep their positions in
    // double until after subtracting the observer, as for the stars.
    const Cached* host = nullptr;
    double nearest = kSystemRangePc;
    for (const auto& c : m_cache)
    {
        const double d = glm::length(c.pos - cam);
        if (d < nearest) { nearest = d; host = &c; }
    }
    if (!host) { m_planets.clear(); m_star = {}; }
    else if (m_star.id != host->id || m_planets.empty())
    {
        Star& s = m_star;
        m_hostPosition = host->pos;
        s.id = host->id;
        s.massSolar = host->mass;
        s.radiusSolar = host->radius;
        s.temperatureK = host->temp;
        s.luminositySolar = host->lum;
        m_planets = GeneratePlanets(s);
    }
    for (const Item& it : items)
        ++out.binStart[it.bin + 1];
    for (size_t i = 0; i < nb + 1; ++i)
        out.binStart[i + 1] += out.binStart[i];
    out.count = static_cast<uint32_t>(items.size());
    out.stars.assign(static_cast<size_t>(out.count) * 8, 0.0f);
    std::vector<uint32_t> fill(out.binStart.begin(), out.binStart.end() - 1);
    for (const Item& it : items)
    {
        float* s = &out.stars[static_cast<size_t>(fill[it.bin]++) * 8];
        s[0] = static_cast<float>(it.rel.x);
        s[1] = static_cast<float>(it.rel.y);
        s[2] = static_cast<float>(it.rel.z);
        s[3] = it.lum;
        s[4] = it.temp;
    }
    if (!host) return;
    const DVec3 centre = modelToTier * (host->pos - cam);
    // Append opaque spheres after all stars, in the always-tested close bin.
    // Negative radius (pc) tags a planet, followed by type and light direction.
    for (const Planet& planet : m_planets)
    {
        const DVec3 orbit = planet.body.orbit.PositionKm(0);
        const auto append = [&](const Satellite& body, DVec3 offset, PlanetType type) {
            const DVec3 rel = centre + offset * (1000.0 / kMetersPerPc);
            const double radius = body.radiusKm * (1000.0 / kMetersPerPc);
            if (radius < glm::length(rel) * 1e-5) return;
            OrbitalBody candidate{body.id,out.count,radius/std::max(1e-30,glm::length(rel))};
            for (auto& selected : out.bodies)
                if (candidate.apparent > selected.apparent) std::swap(candidate,selected);
            const DVec3 light = -glm::normalize(offset);
            out.stars.insert(out.stars.end(), {float(rel.x), float(rel.y), float(rel.z), float(-radius),
                static_cast<float>(type), float(light.x), float(light.y), float(light.z)});
            ++out.count;
            ++out.binStart.back();
        };
        append(planet.body, orbit, planet.type);
        for (const Satellite& moon : planet.moons)
            append(moon, orbit + moon.orbit.PositionKm(0), PlanetType::Airless);
    }
}

} // namespace bhr::universe
