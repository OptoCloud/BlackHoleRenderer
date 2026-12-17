#pragma once

#include "Tools/Regions.h"
#include "Tools/Fjord.h"
#include "Tools/WorldSurface.h"
#include "Universe/ObjectId.h"

#include <vector>

namespace bhr::preview {

// Project individual crowns and stones once per patch. Store their nearest
// depth so the same silhouettes occlude correctly in the reflected view.
class SurfaceCover
{
    using V = glm::dvec3;
    using Kind = Region::Kind;
    using Biome = universe::Biome;
    static constexpr int width = 2560, height = 2048;
    static constexpr double scale = width / 1.4;
public:
    struct Pixel { float z = 0; glm::vec3 colour{}; };
private:
    std::vector<Pixel> pixels;
    static constexpr int side = 3072;
    std::vector<float> shadows;
    double density = 0;

    enum class Form { Stone, Spruce, Broadleaf, Acacia };
    void Shadow(double x, double z, double size, V sun, Form form)
    {
        if (sun.y <= 0) return;
        const double reach = size * density / std::max(0.18,sun.y);
        const double radius = std::max(0.65, size*density*(form == Form::Stone ? 0.94 : form == Form::Spruce ? 0.23 : 0.46));
        const double end = form == Form::Stone ? 0.36 : 0.79;
        const int steps = std::max(1,int(std::ceil(end*reach/radius)));
        for (int k=0; k<=steps; ++k)
        {
            const double t = end*k/steps;
            const double cx = side/2+x*density-t*reach*sun.x, cz = z*density-t*reach*sun.z;
            const double r = radius * (0.56+0.7*t);
            for (int j=std::max(0,int(cz-r)); j<=std::min(side-1,int(cz+r+1)); ++j)
                for (int i=std::max(0,int(cx-r)); i<=std::min(side-1,int(cx+r+1)); ++i)
                {
                    const double d = ((i-cx)*(i-cx)+(j-cz)*(j-cz))/(r*r);
                    auto& opacity = shadows[j*side+i];
                    opacity = std::max(opacity,float(1-glm::smoothstep(0.25,1.,d)));
                }
        }
    }

    void Draw(double x, double y, double z, double size, Form form, double variant)
    {
        const double cx = width / 2 + x * scale / z, cy = height / 2 + y * scale / z;
        const double h = scale * size / z;
        const bool stone = form == Form::Stone;
        if (h < 0.42 || cy + h < 0 || cy - h >= height) return;
        const V tint = stone ? V(0.125,0.118,0.109) : form == Form::Spruce ? V(0.026,0.077,0.047)
                     : form == Form::Acacia ? V(0.16,0.17,0.045) : V(0.048,0.116,0.032);
        for (int j = std::max(0,int(cy - 0.3*h)); j <= std::min(height-1,int(cy+h)); ++j)
        {
            const double t = (j + 0.5 - cy) / h;
            const double branch = std::sin(41*t + variant*18);
            double radius = 0;
            if (stone) radius = std::min(1., 1.65 * (1 - t));
            else if (t > 0.14 && form == Form::Spruce) radius = (1-t) * (0.245 + 0.061*branch);
            else if (t > 0.28 && form == Form::Broadleaf) radius = 0.37 * std::sqrt(std::max(0.,1-std::pow((t-0.64)/0.36,2)));
            else if (t > 0.64 && form == Form::Acacia) radius = 0.69 * std::sqrt(std::max(0.,1-std::pow((t-0.82)/0.18,2)));
            const bool trunk = radius <= 0.001;
            if (trunk) radius = 0.024;
            const double mid = cx + h * (variant-0.5)*t*0.27;
            for (int i = std::max(0,int(mid-h*radius)); i <= std::min(width-1,int(mid+h*radius)); ++i)
            {
                auto& pixel = pixels[j*width+i];
                if (pixel.z && pixel.z < z) continue;
                const double u = (i + 0.5 - mid) / (h*radius);
                const double noise = glm::simplex(glm::dvec2(u*3 + variant*31,t*12));
                if (std::abs(u) > (stone ? 0.94 + 0.1*variant : 0.87 + 0.23*noise)) continue;
                const double light = stone ? (t + 0.2*u > 0.67 ? 1.35 : u < 0.13 - t*0.3 ? 0.84 : 0.42)
                                           : 0.42 + 0.66*t - 0.24*u + 0.35*noise;
                pixel = {float(z), glm::vec3((trunk ? V(0.072,0.038,0.019) : tint)*light*(0.62 + 0.63*variant))};
            }
        }
    }

public:
    template<class Height>
    void Build(uint64_t seed, const Region& region, const Fjord& fjord, const WorldSurface& world,
               Height bed, bool vegetation, V sun)
    {
        if (region.kind == Kind::Dunes) return;
        pixels.assign(width*height, {});
        const bool automatic = region.kind == Kind::Auto;
        const double step = automatic ? 0.12 : 0.72;
        density = side / (automatic ? 216. : 1024.);
        shadows.assign(side*side, 0);
        for (int iz = 4; iz < (automatic ? 1800 : 1400); ++iz)
        {
            for (int ix = -int(iz*0.7); ix <= int(iz*0.7); ++ix)
            {
                uint64_t state = universe::detail::IdMix(seed ^ (uint64_t(iz)<<32) ^ uint32_t(ix));
                auto rand01 = [&] { state = universe::detail::IdMix(state); return universe::detail::UnitFromBits(state); };
                const double x = (ix + rand01())*step, z = (iz + rand01())*step;
                if (std::abs(x) > 510 || (!region.Land() && z < 110)) continue;
                double h = bed(x,z);
                if (h - region.Eye() > 0.56*z || h - region.Eye() < -0.62*z) continue;
                if (!region.Land() && h <= 0) continue;
                const double slope = std::hypot(bed(x+1,z)-h,bed(x,z+1)-h);
                const double patch = glm::simplex(glm::dvec2(x,z)* (automatic ? 0.48 : 0.056) + double(seed%137));
                double trees = 0, stones = 0.034, cold = 0;
                bool dry = false;
                if (automatic)
                {
                    if (z > 29 && rand01() > 29/z) continue;
                    const auto p = world.At(world.Direction(x,z), WorldSurface::cellKm);
                    const auto& a = p.habitat;
                    if (world.Submerged(p) || p.shore.Cover(p.BankHeight())>0.24 || a.env.lakeKm>0 || a.Weight(Biome::Ocean) > 0.24 || a.Weight(Biome::Glacier) > 0.4 || p.valleyIce > 0.1) continue;
                    trees = (a.Weight(Biome::Forest) + a.Weight(Biome::Karst) + 0.13*a.Weight(Biome::Grassland))
                          * glm::smoothstep(-1.,6.,a.env.temperature);
                    dry = a.env.moisture < 0.38;
                    cold = 1-glm::smoothstep(3.,18.,a.env.temperature);
                    stones = 0.077*(1-a.Weight(Biome::Dunes))*(0.2 + a.env.relief + slope);
                }
                else if (region.kind == Kind::Fjord)
                {
                    const auto bank = fjord.At(x,z);
                    const double d = std::abs(x)-bank.edge;
                    if (d < 3)
                    {
                        h = std::min(h,bank.cone+0.61*d);
                        if (h < 0.2 || d > -1) continue;
                        for (int k=0; k<8; ++k)
                        {
                            const double gap = fjord.Field(V(x,h,z),bed(x,z));
                            h -= gap;
                        }
                        if (h < 0.2 || std::abs(fjord.Field(V(x,h,z),bed(x,z))) > 0.12) continue;
                        stones = 0.84;
                    }
                    else if (d > 18 && h < 61) { trees = 0.55; cold = 0.96; }
                    else continue;
                }
                else if (region.kind == Kind::Glacier)
                {
                    const auto ice = region.glacier.At(x,z,0);
                    if (ice.thickness > 0 && ice.moraine < 0.35) continue;
                    stones = slope < 0.54 ? 0.31 : 0.012;
                }
                else if (region.kind == Kind::Coast || region.kind == Kind::Karst)
                {
                    trees = region.kind == Kind::Karst ? 0.91 : 0.74*(1-glm::smoothstep(18.,45.,h));
                    cold = region.kind == Kind::Karst ? 0.03 : 0.62;
                }
                else if (region.kind == Kind::Outback) { trees = 0.044; dry = true; }
                if (region.kind == Kind::Canyon && std::abs(x-region.River(z)) < 10) continue;
                const double chance = rand01();
                const double growth = trees * (1 - glm::smoothstep(0.33,0.78,slope)) * (0.51+patch);
                const double r = rand01();
                if (vegetation && chance < growth)
                {
                    const Form form = dry ? Form::Acacia : rand01() < cold ? Form::Spruce : Form::Broadleaf;
                    const double size = step*(0.95+1.64*r)*(dry ? 0.58 : 1.);
                    Draw(x,h-region.Eye(),z,size,form,rand01());
                    Shadow(x,z,size,sun,form);
                }
                else if (chance > 1-stones*(0.78-patch) && slope < (stones > 0.3 ? 1.25 : 0.52))
                {
                    const double size = step*(0.05+0.64*std::pow(r,5));
                    Draw(x,h-region.Eye(),z,size,Form::Stone,rand01());
                    Shadow(x,z,size,sun,Form::Stone);
                }
            }
        }
    }

    double Shade(double x, double z) const
    {
        const double u = side/2+x*density, v = z*density;
        if (shadows.empty() || u<0 || u>=side-1 || v<0 || v>=side-1) return 1;
        const int k = int(v)*side+int(u);
        return 1 - 0.81*std::lerp(std::lerp(shadows[k],shadows[k+1],u-int(u)),
                                   std::lerp(shadows[k+side],shadows[k+side+1],u-int(u)),v-int(v));
    }

    Pixel Sample(double x, double y) const
    {
        const int i = int(width/2+x*scale), j = int(height/2+y*scale);
        if (pixels.empty() || i<0 || i>=width || j<0 || j>=height) return {};
        return pixels[j*width+i];
    }
};

} // namespace bhr::preview
