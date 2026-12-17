#pragma once

#include <glm/glm.hpp>
#include <array>
#include <cmath>
#include <numbers>

namespace bhr::preview {

// A frozen directional wave spectrum. Positions are body fixed in metres.
// Each band contributes to both mesh height and analytic surface slope.
struct WaterWaves
{
    using V = glm::dvec3;
    struct Band { V k, modulation; double length, amplitude, phase; };
    struct Sample { double height = 0, crest = 0; V slope{0}; };
    std::array<Band,36> bands{};
    double fetch;

    WaterWaves(V seed,bool lake) : fetch(lake ? 0.24 : 1.)
    {
        const V axis = glm::normalize(V(std::sin(seed.x),0.31,std::cos(seed.x)));
        const V side = glm::normalize(glm::cross(axis,V(0,1,0)));
        const V up = glm::cross(axis,side);
        constexpr std::array lengths{32.,21.3,15.1,9.7,6.4,4.3,2.8,1.65,0.98,0.53,0.31,0.17};
        for (size_t i=0;i<bands.size();++i)
        {
            const double angle = i*2.4+seed.z;
            const auto group = i/3;
            const double spread = 0.33+0.105*group;
            const V direction = glm::normalize(axis+spread*(side*std::cos(angle)+up*std::sin(angle)));
            const double length = lengths[group]*fetch*(1.-0.097*(i%3));
            const double k = 2*std::numbers::pi/length;
            bands[i] = {direction*k,glm::normalize(glm::cross(axis,direction))*(0.19*k),
                        length,(0.047-0.0027*group)*glm::smoothstep(0.12,2.8,length/fetch)/k,angle+seed.y};
        }
    }

    Sample Evaluate(V position,V normal,double depth,double pixel) const
    {
        Sample result;
        if (depth<=0 || pixel>=bands.front().length/2) return result;
        // Limit the peak-to-trough height in the surf zone. Filter each
        // band independently so coarse rings cannot alias short waves.
        const double scale = std::min(1.,depth*0.28/fetch);
        for (const auto& band : bands)
        {
            if (band.length<=2*pixel) break;
            const double amplitude = scale*band.amplitude*(1-glm::smoothstep(0.14,0.5,pixel/band.length));
            // Vary the crest direction over a packet. Include the derivative
            // of the phase offset in the slope to keep shading attached.
            const double cross = glm::dot(position,band.modulation);
            const double phase = glm::dot(position,band.k)+band.phase+1.5*std::sin(cross);
            const V gradient = band.k+band.modulation*(1.5*std::cos(cross));
            const double s = std::sin(phase);
            result.height += amplitude*(s+0.14*(2*s*s-1));
            result.slope += gradient*(amplitude*std::cos(phase)*(1+0.56*s));
        }
        result.slope -= normal*glm::dot(normal,result.slope);
        result.crest = result.height/(scale*fetch);
        return result;
    }
};
} // namespace bhr::preview
