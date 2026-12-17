#pragma once

#include "Tools/WorldSurface.h"

namespace bhr::preview {

inline DVec3 OrbitalSurface(DVec3 n, DVec3 sun, bool desert, const WorldSurface& landform,
                            DVec3 viewDir = DVec3(0,0,1))
{
    using V = DVec3;
    using universe::Biome;
    const double footprint = landform.radius*landform.terrain.Spacing();
    const auto point = landform.At(n,footprint);
    const auto& terrain = point.ground;
    const double uplift = terrain.uplift;
    const double elevation = terrain.heightKm / 7.0 + 0.045;
    const double water = point.habitat.Weight(Biome::Ocean);
    V rock = desert ? V(0.51, 0.21, 0.093) * (0.84 + 0.6 * elevation) : landform.Regional(n,point,footprint);
    rock *= 0.85 + terrain.material * 0.5;
    rock = glm::mix(rock, V(0.42, 0.39, 0.36), uplift * (1 - water) * (1 - point.habitat.Weight(Biome::Glacier)) * 0.38);
    if (desert) return rock;
    if (landform.Submerged(point))
        rock = landform.Water(n,point,viewDir,sun,footprint);
    rock *= landform.Shadow(n*(landform.radius+landform.SurfaceKm(point)),sun,footprint);
    for (bool upper : {false,true})
    {
        const V dir = glm::normalize(n+viewDir*(WorldSurface::CloudHeight(upper)/landform.radius));
        rock = glm::mix(rock,V(0.94,0.97,1),landform.Cloud(dir,upper,footprint));
    }
    return rock;
}

} // namespace bhr::preview
