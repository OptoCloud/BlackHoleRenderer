#pragma once

#include "Assets/ImageWriter.h"
#include "Tools/RockProvinces.h"
#include "Tools/EnvelopeWeather.h"
#include "Tools/PreviewParallel.h"
#include "Universe/SurfaceNoise.h"

#include <optional>
#include <string_view>

namespace bhr::preview {

inline std::string_view PlanetLabel(universe::PlanetType type)
{
    constexpr std::array names{"Airless","Arid","Temperate","Ice","Steam","Sub-Neptune","Ice giant","Gas giant"};
    return names[size_t(type)];
}

// Orbital-only optical approximations for bodies outside the wet terrain
// model. Sample in body coordinates. No solid terrain behind a gas envelope.
struct PlanetPortrait
{
    using V = glm::dvec3;
    using Type = universe::PlanetType;
    const universe::Planet& planet;
    RockProvinces rock;
    EnvelopeWeather weather;
    std::optional<MoonSurface> crust, moon;

    PlanetPortrait(const universe::Planet& p,double level,const std::filesystem::path& cache)
        : planet(p),rock(p),weather(p)
    {
        if (p.type==Type::Airless || p.type==Type::Ice) crust.emplace(p.body,level,cache);
        if (!p.moons.empty()) moon.emplace(p.moons.front(),std::max(1.,level-2),cache);
    }

    V Sample(V p,V sun) const
    {
        if (moon)
        {
            const V q=(p-(planet.ringOuter>0 ? V(2.67,0.93,0) : V(1.52,0.63,0)))*(planet.body.radiusKm/moon->body.radiusKm);
            if (glm::dot(q,q)<1) return moon->Shade(q+V(0,0,std::sqrt(1-glm::dot(q,q))),sun);
        }
        const double r2=glm::dot(p,p);
        V base(0.00009,0.00014,0.00032);
        if (r2<1)
        {
            const V n=p+V(0,0,std::sqrt(1-r2));
            base=crust ? rock.Shade(n,sun,*crust) : weather.Shade(n,sun);
        }
        return weather.Rings(p,sun,base);
    }

    int Render(int width,double span,V sun,const std::string& path) const
    {
        const bool rings=planet.ringOuter>0;
        if (rings) span*=std::max(1.55,planet.ringOuter*0.83);
        const int height=width*9/16;
        std::vector<uint8_t> pixels(3*width*height);
        PreviewFor(height,[&](int y) {
            for (int x=0;x<width;++x)
            {
                V light(0);
                for (double dx : {0.25,0.75})
                    for (double dy : {0.25,0.75})
                        light+=0.25*Sample(V(x+dx-width*0.5,height*0.5-y-dy,0)*(span/height)
                                          +V(moon && !rings ? 0.60 : 0.,0,0),sun);
                for (int c=0;c<3;++c)
                    pixels[3*(width*y+x)+c]=uint8_t(255*std::pow(1-std::exp(-2.9*light[c]),1/2.2)+0.5);
            }
        });
        return bhr::WritePngRgb8(path,width,height,pixels.data()) ? 0 : 1;
    }
};

} // namespace bhr::preview
