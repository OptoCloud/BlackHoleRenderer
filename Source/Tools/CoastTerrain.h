#pragma once

#include "Universe/ObjectId.h"
#include "Tools/Regions.h"
#include "Tools/SurfaceCover.h"
#include "Tools/Fjord.h"
#include "Tools/Drainage.h"
#include "Tools/WorldSurface.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace bhr::preview {

// Heights and horizontal distances are in grid cells. The camera looks along +z.
class CoastTerrain
{
    static constexpr int size = 1024, stride = size + 1, columns = 4096;
    using Grid = std::vector<double>;
    struct Point { double angle, depth; };
    std::vector<std::vector<Point>> profiles;
    Grid heights;
    std::vector<Runoff> water;
    std::vector<float> loose;
    SurfaceCover cover;
    Region region;
    const WorldSurface* world;
    Fjord fjord;

    void Generate(uint64_t seed)
    {
        const double phase = double(seed % 6283) * 0.001;
        region.phaseOffset = phase;
        region.glacier = Glacier(phase);
        double amplitude = 120;
        auto displacement = [&] {
            seed = universe::detail::IdMix(seed);
            return amplitude * (double(seed >> 11) * 0x1.0p-52 - 1);
        };
        for (int step = size; step >= 2; step /= 2)
        {
            const int half = step / 2;
            for (int z = half; z < size; z += step)
                for (int x = half; x < size; x += step)
                {
                    const int a = (z - half) * stride + x - half;
                    const int b = a + step * stride;
                    heights[z * stride + x] = (heights[a] + heights[a + step] + heights[b] + heights[b + step])
                                             * 0.25 + displacement();
                }
            for (int z = 0; z <= size; z += half)
                for (int x = (z + half) % step; x <= size; x += step)
                {
                    const int k = z * stride + x;
                    double sum = 0;
                    int count = 0;
                    if (x > 0) { sum += heights[k - half]; ++count; }
                    if (x < size) { sum += heights[k + half]; ++count; }
                    if (z > 0) { sum += heights[k - half * stride]; ++count; }
                    if (z < size) { sum += heights[k + half * stride]; ++count; }
                    heights[k] = sum / count + displacement();
                }
            amplitude *= 0.565;
        }

        // Remove the regional tilt, then cut an open channel between the highlands.
        for (int z = 0; z <= size; ++z)
        {
            const double centre = heights[z * stride + size / 2];
            for (int x = 0; x <= size; ++x)
            {
                double& h = heights[z * stride + x];
                const double side = std::abs(x - size / 2 + 23 * std::sin(z * 0.013) + 0.22 * centre);
                const double bank = glm::smoothstep(0.032 * z + 6, 0.21 * z + 24, side);
                const double relief = 0.074 * z + 0.77 * (h - centre) + 14 * std::sin(z * 0.018 + x * 0.008);
                const double coast = -14 + bank * relief * glm::smoothstep(130., 390., double(z));
                h = region.Height(x - size / 2, z, h - centre, coast, phase);
            }
        }
    }

    void CanyonRiver()
    {
        // Continue a perennial trunk from outside the patch. Sample
        // bank inflows and carry their suspended load down the channel.
        Runoff trunk{120,0,0};
        for (int z = size; z >= 0; --z)
        {
            const double centre = region.River(z);
            const int middle = z*stride + size/2 + int(std::round(centre));
            const double width = Region::HalfWidth(z);
            const double surface = 0.034*z - 4;
            Runoff next;
            next.Receive(trunk,0.034,loose[middle]);
            for (int j = -15; j <= 15; ++j)
            {
                const int k = middle+j;
                const double d = std::abs(j + std::round(centre) - centre) - width;
                if (std::abs(d) < 0.5) next.Receive(water[k],0.09,loose[k]);
                const double bank = surface + std::max(0.,d)*0.53;
                heights[k] = std::lerp(bank,std::max(heights[k],surface+1.),glm::smoothstep(1.,8.,d));
            }
            trunk = next;
            water[middle] = trunk;
        }
    }

    void Erode()
    {
        // Conservative thermal erosion. Move excess material downhill simultaneously
        // so the order in which the cells are visited cannot favour one direction.
        Grid delta(heights.size());
        constexpr std::array offsets{1, -1, stride, -stride, stride + 1, stride - 1, 1 - stride, -1 - stride};
        for (int pass = 0; pass < (region.kind == Region::Kind::Dunes ? 4 : 26); ++pass)
        {
            std::fill(delta.begin(), delta.end(), 0.);
            for (int z = 1; z < size; ++z)
                for (int k = z * stride + 1; k < z * stride + size; ++k)
                {
                    for (int offset : offsets)
                    {
                        const double limit = (std::abs(offset) == stride || std::abs(offset) == 1) ? 0.48 : 0.68;
                        const double flux = 0.11 * std::max(0., heights[k] - heights[k + offset] - limit);
                        delta[k] -= flux;
                        delta[k + offset] += flux;
                    }
                }
            for (size_t i = 0; i < heights.size(); ++i) heights[i] += delta[i];
        }
    }

    double Height(double x, double z) const
    {
        x = std::clamp(x + size / 2, 0., size - 0.001);
        z = std::clamp(z, 0., size - 0.001);
        const int k = int(z) * stride + int(x);
        const double u = x - int(x), v = z - int(z);
        return std::lerp(std::lerp(heights[k], heights[k + 1], u),
                         std::lerp(heights[k + stride], heights[k + stride + 1], u), v);
    }

public:
    CoastTerrain(std::string_view name, const WorldSurface& surface) : region(name), world(&surface) {}
    bool Automatic() const { return region.kind == Region::Kind::Auto; }
    WorldSurface::Point Location(double x, double z) const
    {
        return world->At(world->Direction(x, z), WorldSurface::cellKm);
    }
    const Region& Model() const { return region; }
    struct Hit { double depth, height, dx, dz; double up = 1; };
    const Fjord& Cliffs() const { return fjord; }

    double CoverShade(double x, double z) const { return cover.Shade(x,z); }
    auto Object(double x, double y) const { return cover.Sample(x,y); }
    Runoff Stream(double x, double z) const
    {
        if (water.empty()) return {};
        if (region.kind == Region::Kind::Canyon)
        {
            const int row = std::clamp(int(z+0.5),0,size);
            const double width = Region::HalfWidth(z);
            if (std::abs(x-region.River(z)) > width) return {};
            return water[row*stride+size/2+int(std::round(region.River(row)))];
        }
        const int k = std::clamp(int(z+0.5),0,size)*stride + std::clamp(int(x+size/2+0.5),0,size);
        return water[k];
    }

    glm::dvec3 Basin() const
    {
        if (region.kind == Region::Kind::Fjord) return Runoff{1,0.013,0.63}.Colour(0.7);
        return Runoff{}.Colour(region.kind == Region::Kind::Karst ? 0. : 1.);
    }

    void Build(uint64_t seed, bool vegetation, glm::dvec3 sun)
    {
        heights.assign(stride * stride, 0.);
        const bool canyon = region.kind == Region::Kind::Canyon;
        if (Automatic())
        {
            water.resize(heights.size());
            loose.resize(heights.size());
            for (int z = 0; z <= size; ++z)
                for (int x = 0; x <= size; ++x)
                {
                    const int k = z*stride+x;
                    const auto p = Location(x-size/2,z);
                    heights[k] = world->Height(x-size/2,z,p);
                    const auto& e = p.habitat.env;
                    const double rain = world->climate.Water() * e.moisture * glm::smoothstep(-4.,3.,e.temperature);
                    water[k] = {rain,0,rain*std::max(e.ice,p.valleyIce)};
                    loose[k] = float((1-e.rock)*(1-p.habitat.Weight(universe::Biome::Forest)));
                }
            Route(heights,stride,water,loose,false);
        }
        else
        {
            Generate(seed);
            if (region.kind == Region::Kind::Canyon || region.kind == Region::Kind::Outback ||
                region.kind == Region::Kind::Karst || region.kind == Region::Kind::Fjord)
            {
                water.assign(heights.size(), Runoff{region.kind == Region::Kind::Outback ? 0.25 : 1.});
                loose.resize(heights.size());
                for (size_t k=0; k<heights.size(); ++k)
                    loose[k] = float(0.5 + 0.43 * std::sin(heights[k]*0.31 + 0.013*(k/stride)));
                Route(heights,stride,water,loose,true);
                if (!canyon) water.clear();
            }
            if (region.kind != Region::Kind::Glacier) Erode();
            if (canyon) CanyonRiver();
        }
        if (region.kind == Region::Kind::Fjord)
        {
            // Glacial polish removes the shortest wavelengths of the exposed
            // bedrock. Apply before carving the face so its toe stays distinct.
            Grid smooth = heights;
            for (int pass = 0; pass < 16; ++pass)
            {
                for (int z = 1; z < size; ++z)
                    for (int k = z * stride + 1; k < z * stride + size; ++k)
                        smooth[k] = 0.2 * (heights[k] + heights[k - 1] + heights[k + 1]
                                          + heights[k - stride] + heights[k + stride]);
                heights.swap(smooth);
            }
            fjord.Build(seed, size);
        }
        cover.Build(seed,region,fjord,*world,[&](double x,double z){ return Height(x,z); },vegetation,sun);
        if (!fjord.banks.empty()) return;
        // Keep only record highs along each sight line, shared with the water reflections.
        profiles.assign(columns, {});
        for (int i = 0; i < columns; ++i)
        {
            const double slope = (double(i) / (columns - 1) - 0.5) * 1.4;
            auto& profile = profiles[i];
            for (int z = Automatic() ? 1 : region.Land() ? 4 : 110; z < size && std::abs(slope * z) < size / 2 - 1; ++z)
            {
                const double bed = Height(slope * z, z);
                const double h = bed;
                const double angle = (h - region.Eye()) / z;
                if ((region.Land() || angle > 0) && (profile.empty() || angle > profile.back().angle))
                    profile.push_back({angle, double(z)});
            }
        }
    }

    double Visibility(double x, double z, double h, glm::dvec3 sun) const
    {
        if (sun.y <= 0) return 0;
        if (region.kind == Region::Kind::Fjord) return 1;
        double visibility = 1;
        for (double t = 1.4; t < 200; t *= 1.27)
        {
            const double u = x + sun.x * t, v = z + sun.z * t;
            if (std::abs(u) >= size / 2 || v >= size || v < 0) break;
            const double gap = h + t * sun.y - Height(u, v);
            visibility = std::min(visibility, glm::smoothstep(-0.035, 0.035, (gap + 0.34) / t));
            if (visibility == 0) break;
        }
        return visibility;
    }

    Hit TraceFjord(double x, double y) const
    {
        using V = glm::dvec3;
        const auto field = [&](V p) { return fjord.Field(p, Height(p.x, p.z)); };
        const V ray(x, y, 1);
        // Skip the open channel and all points above the highest possible relief.
        double start = std::max(110., 12. / std::max(0.001, std::abs(x)));
        const double end = std::min({double(size - 1), 510. / std::max(0.001, std::abs(x)), 240. / std::max(0.001, y)});
        for (double t = start; t < end;)
        {
            const double gap = field(ray * t);
            if (gap <= 0)
            {
                for (int i = 0; i < 10; ++i)
                {
                    const double mid = (start + t) * 0.5;
                    if (field(ray * mid) > 0) start = mid;
                    else t = mid;
                }
                const V p = ray * t;
                auto grad = [&](V v) { return field(p + v) - field(p - v); };
                return {t, p.y, -grad(V(0.32, 0, 0)), -grad(V(0, 0, 0.32)), grad(V(0, 0.32, 0))};
            }
            start = t;
            t += std::clamp(0.38 * gap, 0.28, 12.);
        }
        return {};
    }

    Hit Trace(double x, double y) const
    {
        if (!fjord.banks.empty()) return TraceFjord(x, y);
        const auto& line = profiles[std::clamp(int((x / 1.4 + 0.5) * (columns - 1) + 0.5), 0, columns - 1)];
        const auto it = std::lower_bound(line.begin(), line.end(), y,
            [](const Point& point, double angle) { return point.angle < angle; });
        if (it == line.end()) return {};
        double z = it->depth;
        if (it != line.begin() && (it - 1)->depth == z - 1)
            z -= (it->angle - y) / (it->angle - (it - 1)->angle);
        const double u = x * z;
        return {z, y * z + region.Eye(), (Height(u + 1, z) - Height(u - 1, z)) * 0.5,
                (Height(u, z + 1) - Height(u, z - 1)) * 0.5};
    }
};

} // namespace bhr::preview
