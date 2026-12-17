#pragma once

#include "Universe/BodyTerrain.h"
#include <algorithm>
#include <cmath>

namespace bhr::preview {

struct MoonSurface
{
    using V = glm::dvec3;
    universe::Satellite body;
    universe::BodyTerrain terrain;

    MoonSurface(const universe::Satellite& moon, double level, const std::filesystem::path& cache)
        : body(moon), terrain(moon, universe::Geology::Lunar, level, cache) {}

    V Shade(V n, V sun) const
    {
        if (glm::dot(n,sun)<-0.04) return V(0.0003);
        return Shade(n,sun,terrain.Sample(n));
    }

    V Shade(V n,V sun,const universe::TerrainSample& sample) const
    {
        const double mu = glm::dot(n, sun);
        const V east = glm::normalize(glm::cross(std::abs(n.y) < 0.99 ? V(0, 1, 0) : V(1, 0, 0), n));
        const V north = glm::cross(n, east);
        const double step = terrain.Spacing();
        auto slope = [&](V dir) {
            const auto a = terrain.Sample(glm::normalize(n + step * dir));
            const auto b = terrain.Sample(glm::normalize(n - step * dir));
            return (a.heightKm - b.heightKm) / (2 * step * body.radiusKm);
        };
        const V normal = glm::normalize(n - slope(east) * east - slope(north) * north);
        double direct = std::max(0., glm::dot(normal, sun));
        if (mu < 0.48 && direct > 0)
        {
            const V start = n * (body.radiusKm + sample.heightKm);
            for (double d = step * body.radiusKm; d < 160; d *= 1.55)
            {
                const V p = start + sun * d;
                if (glm::length(p) < body.radiusKm + terrain.Sample(glm::normalize(p)).heightKm - 0.005)
                {
                    direct = 0;
                    break;
                }
            }
        }
        return V(1, 0.967, 0.91) * double(sample.material) * (0.003 + direct);
    }
};

} // namespace bhr::preview
