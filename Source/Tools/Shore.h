#pragma once

#include "Universe/Perlin.h"

namespace bhr::preview {

// Body-fixed foreshore and shelf. Depth, exposed beach and water optics
// use the same substrate. Elevations are relative to the local waterline.
struct Shore
{
    using V = glm::dvec3;
    double sand = 0, carbonate = 0, bank = 0;

    static Shore Survey(V pos,V seed,double temperature,double rugged,double load,bool fresh)
    {
        const double warm = glm::smoothstep(13.,26.,temperature);
        const double clear = 1-glm::smoothstep(0.03,0.46,load);
        const double platform = universe::Perlin(pos/170.+seed)+0.35*universe::Perlin(pos/41.-seed);
        const double gentle = 1-glm::smoothstep(0.06,0.58,rugged);
        const double sand = gentle*glm::smoothstep(-0.44,0.02,platform+0.21*warm);
        const double lime = fresh ? 0. : warm*clear;
        return {sand,lime,sand*(0.35+0.65*lime)};
    }

    double Profile(double km) const
    {
        if (km<0)
        {
            const double d = -km;
            // Shallow platform, then a gradual transition to the outer
            // shelf. Keep the sign and the deep bathymetry unchanged.
            const double shallows = 1-glm::smoothstep(0.025,0.58,d);
            const double face = 0.004*(1-std::exp(-d/0.005));
            return -std::lerp(d,0.16*d+face,bank*shallows);
        }
        const double berm = 0.0013*glm::smoothstep(0.,0.004,km)*(1-glm::smoothstep(0.004,0.014,km));
        return km+sand*(berm-0.36*km*(1-glm::smoothstep(0.,0.024,km)));
    }

    V Sand(double height) const
    {
        const V dry = glm::mix(V(0.53,0.37,0.21),V(0.87,0.79,0.59),carbonate);
        return dry*std::lerp(0.55,1.,glm::smoothstep(0.,0.0019,height));
    }

    double Cover(double height) const
    {
        return sand*(1-glm::smoothstep(0.002,0.008,height));
    }
};
} // namespace bhr::preview
