#pragma once

#include "Tools/WorldSurface.h"
#include "Universe/ObjectId.h"

namespace bhr::preview {

// Spherical strips of roughly equal-area candidate cells. The row decides
// the circumference, so the same cell has one identity across the date line.
struct Vegetation
{
    using V = glm::dvec3;
    static constexpr double pi = std::numbers::pi;
    static constexpr double spacingKm = 0.008;
    enum class Species { Spruce, Broadleaf, Acacia };
    struct Tree
    {
        uint64_t id;
        V direction;
        double baseKm, heightKm;
        Species species;
    };

    static double Unit(uint64_t key)
    {
        return universe::detail::UnitFromKey(key);
    }

    template<class Visit>
    static void Cells(V focus, double radius, double reach, uint64_t seed, Visit visit)
    {
        const int rows = int(std::ceil(pi*radius/spacingKm));
        const double step = pi/rows;
        const double lat = std::asin(std::clamp(focus.y,-1.,1.));
        const double lon = std::atan2(focus.x,focus.z);
        const double arc = reach/radius;
        const int first = std::max(0,int((lat+pi/2-arc)/step));
        const int last = std::min(rows-1,int((lat+pi/2+arc)/step));
        for (int row = first; row <= last; ++row)
        {
            const double b = (row+0.5)*step-pi/2;
            const int count = std::max(1,int(std::round(2*rows*std::cos(b))));
            const double da = 2*pi/count;
            const double c = std::max(1e-16,std::cos(b)*std::cos(lat));
            const double extent = 2*std::asin(std::min(1.,std::sin((arc+step)/2)/std::sqrt(c)));
            const int begin = int(std::floor((lon-extent)/da));
            const int end = std::min(begin+count-1,int(std::floor((lon+extent)/da)));
            for (int i = begin; i <= end; ++i)
            {
                const int col = (i%count+count)%count;
                const uint64_t id = universe::detail::IdMix(seed ^ (uint64_t(row)<<32) ^ uint32_t(col));
                const double a = (col+0.09+0.82*Unit(id))*da;
                const double l = b+step*0.82*(Unit(id+1)-0.5);
                const V n(std::cos(l)*std::sin(a),std::sin(l),std::cos(l)*std::cos(a));
                if (glm::length(n-focus)*radius <= reach) visit(id,n);
            }
        }
    }

    static std::optional<Tree> Grow(const WorldSurface& world, uint64_t id, V n)
    {
        using B = universe::Biome;
        // Biome weights sum to one. Reject impossible candidates before
        // sampling the terrain, including both slope probes.
        const double grove = glm::simplex(n*(world.radius*7)+world.offset);
        const double chance = Unit(id+2);
        if (chance >= 0.65+grove) return {};
        const auto p = world.At(n,WorldSurface::cellKm,8);
        const auto& h = p.habitat;
        if (world.Submerged(p) || p.shore.Cover(p.BankHeight())>0.24 || p.valleyIce > 0 || h.env.temperature <= -2) return {};
        const double density = (h.Weight(B::Forest)+h.Weight(B::Karst)+0.12*h.Weight(B::Grassland))
                             * glm::smoothstep(-2.,6.,h.env.temperature) * (0.65+grove);
        if (chance >= density) return {};
        const V east = glm::normalize(V(n.z,0,-n.x));
        auto rise = [&](V dir) {
            return world.At(glm::normalize(n+dir*(0.006/world.radius)),WorldSurface::cellKm,8).ground.heightKm
                 - p.ground.heightKm;
        };
        if (std::hypot(rise(east),rise(glm::cross(n,east))) > 0.004) return {};
        const auto type = h.env.moisture < 0.38 ? Species::Acacia :
            Unit(id+3) > glm::smoothstep(3.,18.,h.env.temperature) ? Species::Spruce : Species::Broadleaf;
        const double height = (0.009+0.016*Unit(id+4))*(type == Species::Acacia ? 0.52 : 1.);
        return Tree{id,n,p.ground.heightKm,height,type};
    }
};

} // namespace bhr::preview
