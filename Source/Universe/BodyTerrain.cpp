#include "Universe/BodyTerrain.h"

#include "Universe/SurfaceNoise.h"
#include "Universe/TerrainStream.h"
#include "Universe/TerrainNoise.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <fstream>
#include <mutex>
#include <numbers>
#include <stdexcept>

namespace bhr::universe {
namespace {

using V = DVec3;
constexpr double pi = std::numbers::pi;
constexpr int cells = 64;
constexpr int bins = 32;

struct Random
{
    uint64_t state;
    double Next()
    {
        state = detail::IdMix(state);
        return detail::UnitFromBits(state);
    }
    V Direction()
    {
        const double z = 2 * Next() - 1, phi = 2 * pi * Next();
        const double r = std::sqrt(1 - z * z);
        return {r * std::cos(phi), r * std::sin(phi), z};
    }
};

struct Impact
{
    V centre;
    double radius, freshness, datum;
    CraterShape shape;
};

int Bin(double x) { return std::clamp(int((x + 1) * (bins / 2)), 0, bins - 1); }
int Index(int x, int y, int z) { return (z * bins + y) * bins + x; }

struct Tile
{
    std::once_flag ready;
    using Data = std::array<TerrainSample, (cells + 1) * (cells + 1)>;
    std::unique_ptr<Data> data;
};

TerrainSample Mix(TerrainSample a, TerrainSample b, float t)
{
    return {std::lerp(a.heightKm, b.heightKm, t), std::lerp(a.uplift, b.uplift, t),
            std::lerp(a.material, b.material, t)};
}

} // namespace

// Lunar Sourcebook, ch. 4, table 4.1 (Pike). Kilometres, fresh final craters.
// Blend across the morphology transition. Do not extend these fits to basins.
CraterShape CraterShape::Fresh(double d)
{
    const double t = glm::smoothstep(12., 20., d);
    const double depth = std::lerp(0.196 * std::pow(d, 1.010), 1.044 * std::pow(d, 0.301), t);
    const double rim = std::lerp(0.036 * std::pow(d, 1.014), 0.236 * std::pow(d, 0.399), t);
    return {d, depth, rim, std::min(0.65, std::lerp(0.031 * std::pow(d, 0.765), 0.187 * std::pow(d, 0.249), t))};
}

double CraterShape::Apply(double r, double existing, double datum, double freshness) const
{
    if (r >= 2.5) return existing;
    if (r >= 1)
    {
        // Ejecta drape the pre-existing slopes. Fade the blanket at the cutoff.
        return existing + freshness * rimKm * (1 - glm::smoothstep(1.6, 2.5, r)) / (r * r * r);
    }
    const double complex = glm::smoothstep(12., 22., diameterKm);
    const double u = std::clamp((r - floorFraction) / (1 - floorFraction), 0., 1.);
    const double steps = u * (1.4 - 0.4 * u);
    const double wall = std::lerp(u * u, steps, complex);
    const double peak = complex * 0.28 * (1 - glm::smoothstep(0., 0.18, r));
    const double base = std::lerp(datum, existing, glm::smoothstep(floorFraction, 1., r));
    return base + freshness * (rimKm + depthKm * (wall + peak - 1));
}

#ifndef BHR_TERRAIN_SIMD
detail::NoiseFields detail::ContinentalNoise(DVec3 p)
{
    return EvaluateFields(p,[](DVec3 point,int count){ return SurfaceNoise(point,count); });
}

const char* detail::TerrainTarget() { return "GLM"; }
#endif

struct BodyTerrain::Impl
{
    struct Plate { V axis, rotation; };
    std::array<Plate, 14> plates;
    std::vector<Impact> impacts;
    std::vector<std::vector<int>> buckets;
    V seed;
    double lod;
    Geology geology;
    std::filesystem::path cache;
    std::vector<std::unique_ptr<Tile[]>> levels;
    mutable std::atomic<size_t> generated{0};
    using Stream = detail::TerrainStream<Tile::Data>;
    std::unique_ptr<Stream> stream;

    Impl(const Satellite& body, Geology type, double target, std::filesystem::path root)
        : lod(target), geology(type)
    {
        if (!(target >= 0 && target <= 8) || !(body.radiusKm > 0)) throw std::invalid_argument("Invalid terrain parameters");
        // Site surveys can request finer tiles than the current view.
        // Only tile handles are reserved here. Heights load on demand.
        for (int i = 0; i <= 8; ++i) levels.push_back(std::make_unique<Tile[]>(2 << (2 * i)));
        const auto id = body.id.value;
        seed = SurfaceOffset(body.id);
        if (!root.empty())
        {
            cache = root / ("terrain-v2-" + std::to_string(id) + "-" + std::to_string(body.radiusKm)
                           + (type == Geology::Plates ? "-plates-v7" : "-moon-v3"));
            std::filesystem::create_directories(cache);
        }
        Random random{id};
        if (type == Geology::Plates)
        {
            for (size_t i = 0; i < plates.size(); ++i)
            {
                const double z = (i + 0.5) / 7 - 1, phi = 2.399963 * i + seed.y;
                const double r = std::sqrt(1 - z * z);
                plates[i] = {{r * std::cos(phi), z, r * std::sin(phi)}, random.Direction()};
            }
            return;
        }

        buckets.resize(bins * bins * bins);
        // Size and formation time are independent. Each impact samples the local
        // pre-impact surface before being entered in the spatial index.
        auto impact = [&](V n, double d, double freshness) {
            const int i = int(impacts.size());
            const double radius = 0.5 * d / body.radiusKm;
            const double datum = Lunar(n).heightKm;
            impacts.push_back({n, radius, freshness, datum, CraterShape::Fresh(d)});
            const double extent = (d > 55 ? 5.0 : 2.65) * radius;
            for (int z = Bin(n.z - extent); z <= Bin(n.z + extent); ++z)
                for (int y = Bin(n.y - extent); y <= Bin(n.y + extent); ++y)
                    for (int x = Bin(n.x - extent); x <= Bin(n.x + extent); ++x)
                        buckets[Index(x, y, z)].push_back(i);
        };
        Random fragments{id ^ 0x32845};
        for (int i = 0; i < 30000; ++i)
        {
            const V n = random.Direction();
            const double d = std::min(250., body.radiusKm * 0.16) / std::sqrt(1 + 1200 * random.Next());
            const double age = double(i) / 30000;
            const double freshness = 0.18 + 0.82 * age * age;
            impact(n, d, freshness);
            if (d <= 55) continue;
            // Dependent ejecta chains arrive before any later primary.
            for (int j = 0; j < 3; ++j)
            {
                const V tangent = glm::normalize(glm::cross(n, fragments.Direction()));
                const int count = 3 + int(6 * fragments.Next());
                const double start = 1.1 + fragments.Next();
                for (int k = 0; k < count; ++k)
                {
                    const V dir = tangent * (start + k * 0.095) + 0.065 * fragments.Direction();
                    impact(glm::normalize(n + dir * (d / body.radiusKm)), d * (0.026 + 0.052 * fragments.Next()), freshness * 0.78);
                }
            }
        }
    }

    TerrainSample Lunar(V n) const
    {
        const V p = n * 3.0 + seed;
        const double highland = glm::smoothstep(-0.24, 0.12, SurfaceNoise(p, 5));
        double h = 1.7 * highland + (0.22 + highland) * SurfaceNoise(p * 1.8, 9);
        double dust = 0.12 + 0.14 * highland + 0.044 * SurfaceNoise(p * 8.0, 6);
        for (int i : buckets[Index(Bin(n.x), Bin(n.y), Bin(n.z))])
        {
            const auto& c = impacts[i];
            const V delta = (n - c.centre) / c.radius;
            const double dist = glm::length(delta);
            if (dist < 5 && dist > 1 && c.shape.diameterKm > 55)
            {
                const double streak = SurfaceNoise(delta * (8. / dist) + c.centre * 32., 4);
                dust += 0.082 * glm::smoothstep(0.14, 0.62, streak) * std::pow(c.freshness, 3)
                      * (1 - glm::smoothstep(1., 5., dist)) * glm::smoothstep(1., 1.3, dist);
            }
            if (dist > 2.65) continue;
            const double fracture = SurfaceNoise(delta * 4.7 + seed, 5);
            const double r = dist * (1 + 0.044 * SurfaceNoise(delta * 2.0 + seed, 4));
            const double collapse = glm::smoothstep(16., 40., c.shape.diameterKm);
            const double walls = glm::smoothstep(0.35, 0.72, r) * (1 - glm::smoothstep(0.92, 1.1, r));
            const double ledge = std::sin(23 * r + 5 * fracture) * glm::smoothstep(-0.2, 0.3, fracture);
            h = c.shape.Apply(r, h, c.datum, c.freshness);
            h += c.shape.depthKm * c.freshness * (1 - glm::smoothstep(0.9, 1.35, r))
               * (0.026 * SurfaceNoise(delta * 12. + seed, 5) + collapse * walls * (0.036 * ledge + 0.11 * fracture));
            const double ejecta = std::max(0., 1 - std::abs(r - 1) * 1.7);
            dust = std::lerp(dust, 0.32, ejecta * c.freshness * 0.48);
        }
        return {float(h), 0, float(dust)};
    }

    TerrainSample Continental(V n) const
    {
        const V p = n * 3.2 + seed;
        const auto fields = detail::ContinentalNoise(p);
        const V warp = glm::normalize(n + 0.115 * fields.warp);
        double first = -2, second = -2;
        Plate a{}, b{};
        for (const auto& plate : plates)
        {
            const double score = glm::dot(plate.axis, warp);
            if (score > first)
            {
                second = first;
                b = a;
                first = score;
                a = plate;
            }
            else if (score > second)
            {
                second = score;
                b = plate;
            }
        }
        // The signed coordinate is positive on the current plate. Sample
        // crust on both sides of the same boundary to determine polarity.
        const V normal = glm::normalize(a.axis-b.axis);
        const double distance = glm::dot(warp,normal);
        const V edge = warp-normal*distance;
        const double approach = glm::dot(glm::cross(b.rotation-a.rotation,warp),normal);
        auto crust = [&](V dir) { return SurfaceNoise(seed + dir*0.98,2)-0.12; };
        const double own = crust(glm::normalize(edge+0.075*normal));
        const double other = crust(glm::normalize(edge-0.075*normal));
        const double continental = glm::smoothstep(-0.18,0.09,std::min(own,other));
        const double polarity = std::tanh(12*(own-other));
        const double convergence = glm::smoothstep(0.02,0.95,approach);
        auto belt = [](double x) { return std::exp(-x*x); };
        const double arc = belt((distance-0.029*polarity)/0.021);
        const double collision = belt(distance/0.058);
        const double trench = belt((distance+0.006*polarity)/0.009)*(1-continental);
        const double uplift = convergence*std::lerp(arc,collision,continental);
        const double ridge = std::pow(1-std::min(1.,std::abs(fields.ridge)),3);
        const double folds = 0.5+0.5*std::cos(560*distance+fields.folds*4);
        const double rift = glm::smoothstep(0.08,1.,-approach)*belt(distance/0.018);
        // Displace the coastline along connected contours. Vary incision
        // by province so rocky margins alternate with quieter lowlands.
        const double broken = glm::smoothstep(-0.4,0.36,fields.broken);
        const V indent = fields.indent;
        const double basement = crust(glm::normalize(warp+indent*(0.008+0.036*broken)));
        const double shore = glm::smoothstep(0.,0.18,std::abs(basement));
        // Strong extension continues to lower a narrow axial graben within
        // the broad rift shoulders. Suppress this on oceanic spreading ridges.
        const double axial = belt(distance/0.008)*glm::smoothstep(0.65,1.85,-approach)
                           *glm::smoothstep(-0.16,0.,crust(warp));
        const double h = 7*(basement+(0.021+0.093*shore)*fields.relief)
                       + uplift*(1.65+2.6*ridge+1.25*folds) - convergence*trench*2.7
                       - 0.19*axial + rift*(0.85-1.5*glm::smoothstep(-0.32,-0.08,crust(warp)));
        return {float(h),float(uplift),float(ridge)};
    }

    void Fill(detail::TileKey key, Tile::Data& data, const Tile::Data* parent) const
    {
        const auto [l,x,y] = key;
        std::filesystem::path path;
        if (!cache.empty())
        {
            path = cache / (std::to_string(l) + "-" + std::to_string(x) + "-" + std::to_string(y) + ".bin");
            std::ifstream in(path, std::ios::binary);
            if (in.read(reinterpret_cast<char*>(data.data()), sizeof(data))) return;
        }
        ++generated;
        if (l && !parent) parent = &Get(l - 1, x / 2, y / 2);
        const int rows = cells << l;
        for (int j = 0; j <= cells; ++j)
        {
            const int row = y * cells + j;
            const double lat = pi * (double(row) / rows - 0.5);
            for (int i = 0; i <= cells; ++i)
            {
                auto& out = data[j * (cells + 1) + i];
                if (parent && (i % 2 == 0) && (j % 2 == 0))
                {
                    const int u = (x % 2 * cells + i) / 2, v = (y % 2 * cells + j) / 2;
                    out = (*parent)[v * (cells + 1) + u];
                    continue;
                }
                const double lon = pi * (double((x * cells + i) % (2 * rows)) / rows - 1.);
                const double radius = (row == 0 || row == rows) ? 0 : std::cos(lat);
                const V n(radius * std::sin(lon), std::sin(lat), radius * std::cos(lon));
                out = geology == Geology::Plates ? Continental(n) : Lunar(n);
            }
        }
        if (!cache.empty())
        {
            std::ofstream file(path, std::ios::binary);
            file.write(reinterpret_cast<const char*>(data.data()), sizeof(data));
            file.close();
            if (!file) throw std::runtime_error("Cannot save terrain tile");
        }
    }

    const Tile::Data& Get(int l, int x, int y) const
    {
        Tile& tile = levels[l][y * (2 << l) + x];
        std::call_once(tile.ready, [&] {
            tile.data = std::make_unique<Tile::Data>();
            Fill({l,x,y}, *tile.data, nullptr);
        });
        return *tile.data;
    }
};

BodyTerrain::BodyTerrain(const Satellite& body, Geology geology, double level, std::filesystem::path cache)
    : m_impl(std::make_unique<Impl>(body, geology, level, std::move(cache))) {}
BodyTerrain::~BodyTerrain() = default;
double BodyTerrain::Spacing() const { return pi / (cells * std::exp2(m_impl->lod)); }
size_t BodyTerrain::GeneratedTiles() const { return m_impl->generated.load(); }

TerrainSample BodyTerrain::Sample(DVec3 n) const
{
    return SampleAt(n, m_impl->lod);
}

TerrainSample BodyTerrain::SampleAt(DVec3 n, double lod) const
{
    if (!(lod >= 0 && lod <= 8)) throw std::out_of_range("Terrain detail");
    const int l = int(std::ceil(lod));
    const auto fine = SampleLevel(n, l);
    if (l == lod) return fine;
    return Mix(fine, SampleLevel(n, l - 1), float(l - lod));
}

namespace {
struct GridPoint
{
    double u,v;
    detail::TileKey key;
};

GridPoint Locate(DVec3 n, int l)
{
    const double step = pi / (cells << l);
    const double u = (std::atan2(n.x, n.z) + pi) / step;
    const double v = (std::asin(std::clamp(n.y, -1., 1.)) + pi / 2) / step;
    return {u,v,{l,std::min(int(u)/cells,(2<<l)-1),std::min(int(v)/cells,(1<<l)-1)}};
}
} // namespace

void BodyTerrain::StartStreaming(size_t tileBudget, DVec3 focus)
{
    if (m_impl->stream) throw std::logic_error("Terrain already streaming");
    auto stream = std::make_unique<Impl::Stream>(tileBudget,
        [impl=m_impl.get()](detail::TileKey key, Tile::Data& data, const Tile::Data* parent) {
            impl->Fill(key,data,parent);
        });
    std::vector<detail::TileKey> pins;
    for (int l=0; l<=1; ++l)
        for (int y=0; y<(1<<l); ++y)
            for (int x=0; x<(2<<l); ++x)
                pins.push_back({l,x,y});
    const auto centre = Locate(focus,8).key;
    for (int y=-1; y<=1; ++y)
        for (int x=-1; x<=1; ++x)
        {
            detail::TileKey key{8,(centre.x+x+512)%512,std::clamp(centre.y+y,0,255)};
            for (; key.level>1; key=key.Parent()) pins.push_back(key);
        }
    // Each coarser level adds at most four distinct ancestors. Even across
    // the date line this needs at most 10 + 9 + 6*4 = 43 unique tiles.
    for (auto key : pins) m_impl->Get(key.level,key.x,key.y);
    stream->Advance();
    for (auto [l,x,y] : pins)
        stream->Pin({l,x,y},m_impl->levels[l][y*(2<<l)+x].data);
    m_impl->levels.clear();
    m_impl->stream = std::move(stream);
}

void BodyTerrain::AdvanceStreaming()
{
    if (!m_impl->stream) throw std::logic_error("Terrain streaming disabled");
    m_impl->stream->Advance();
}

size_t BodyTerrain::ResidentTiles() const { return m_impl->stream ? m_impl->stream->Resident() : 0; }
size_t BodyTerrain::PendingTiles() const { return m_impl->stream ? m_impl->stream->Pending() : 0; }

TerrainSample BodyTerrain::SampleLevel(DVec3 n, int l) const
{
    if (l < 0 || l > 8) throw std::out_of_range("Terrain level");
    auto [u,v,key] = Locate(n,l);
    const auto& data = m_impl->stream ? m_impl->stream->Find(key) : m_impl->Get(l,key.x,key.y);
    const int scale = 1 << (l-key.level);
    u /= scale;
    v /= scale;
    const int x = std::min(int(u), (2 * cells << key.level) - 1);
    const int y = std::min(int(v), (cells << key.level) - 1);
    const int a = y % cells * (cells + 1) + x % cells, b = a + cells + 1;
    const float dx = float(u - x), dy = float(v - y);
    const auto sample = Mix(Mix(data[a], data[a + 1], dx), Mix(data[b], data[b + 1], dx), dy);
    if (m_impl->stream)
    {
        const float weight = m_impl->stream->DetailWeight(key,u-key.x*cells,v-key.y*cells,cells);
        if (weight<1) return Mix(SampleLevel(n,key.level-1),sample,weight);
    }
    return sample;
}

} // namespace bhr::universe
