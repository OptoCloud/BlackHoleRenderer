#pragma once

#include "Universe/Perlin.h"
#include "Universe/ObjectId.h"

namespace bhr::preview {

// Sand cover and exposed rock use the same body-fixed coordinates for
// geometry and colour. All scales and heights are in kilometres.
struct Desert
{
    using V = glm::dvec3;
    double sand = 0, rock = 0, drift = 0;

    static double Dune(V point,V wind)
    {
        // Stretch crests across the wind. An offset sample biases the
        // slip face without repeating one cross section across the erg.
        const V q = point+wind*(3.4*glm::dot(point,wind));
        const double crest = universe::Perlin(q)+0.34*universe::Perlin(q*2.36);
        const double lee = universe::Perlin(q+0.24*wind);
        return glm::smoothstep(-0.34,0.54,crest)*(0.64+0.36*glm::smoothstep(-0.35,0.14,lee));
    }

    static Desert Sample(V p,V seed,double elevation,double footprint)
    {
        using universe::Perlin;
        const V wind = glm::normalize(V(0.73,0.21,-0.58));
        const V streaks = p-0.85*glm::dot(p,wind)*wind;
        const double drift = Perlin(streaks/72.+seed);
        const double supply = 0.74*Perlin(p/1380.+seed)+0.33*Perlin(p/460.+seed);
        const double erosion = Perlin(p/157.+seed)+0.27*Perlin(p/43.+seed);
        const double cover = supply+0.18*drift-0.16*elevation-0.14*erosion;
        const double sand = glm::smoothstep(-0.29,0.16,cover);
        const double visible = (1-sand)*(1-glm::smoothstep(7.,32.,footprint));
        if (visible<=0) return {sand,0,drift};

        // Each basin is finite. Its strike, dip, resistant horizons and
        // lateral extent are independent of the eroded surface. The taper
        // reaches zero before the set of candidate centres changes.
        const V q = p/1260.+seed;
        const auto cell = glm::ivec3(glm::floor(q));
        double rock = 0;
        for (int corner=0;corner<8;++corner)
        {
            const auto c = cell+glm::ivec3(corner&1,(corner>>1)&1,corner>>2);
            const V delta = q-V(c);
            const double r2 = glm::dot(delta,delta);
            if (r2>=1) continue;
            const uint64_t key = universe::detail::IdMix(uint64_t(c.x)*73856093 ^ uint64_t(c.y)*19349663 ^ uint64_t(c.z)*83492791);
            auto u = [key](int i){ return universe::detail::UnitFromKey(key+i); };
            const V dip = glm::normalize(V(u(0),u(1),u(2))-0.5);
            const double along = glm::dot(delta,glm::cross(dip,glm::normalize(p)));
            const double distance = glm::dot(delta,dip)+along*along*(u(3)-0.5);
            const double section = distance*(4+5*u(4))+0.34*elevation+0.15*erosion;
            double bed = -1.4+u(5);
            for (int i=0;i<3;++i)
            {
                const int j = 6+i*4;
                const double reach = 1-glm::smoothstep(0.05,0.50+0.45*u(j),r2);
                const double thickness = 0.05+0.32*u(j+1);
                const double height = section-bed;
                const double edge = 0.025+footprint*0.006;
                const double ledge = glm::smoothstep(-edge,edge,height)
                                  *(1-glm::smoothstep(thickness,2*thickness+edge,height));
                rock = std::max(rock,ledge*reach*(0.32+0.68*u(j+2)));
                bed += thickness+0.32+1.02*u(j+3);
            }
        }
        return {sand,rock*visible,drift};
    }
};
} // namespace bhr::preview
