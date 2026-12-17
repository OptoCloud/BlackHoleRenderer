#pragma once

#include "Universe/PlanetSystem.h"
#include "Universe/SurfaceNoise.h"

namespace bhr::preview {

struct EnvelopeWeather
{
    using V=glm::dvec3;
    using R=universe::SurfaceRegime;
    V seed,axis,storm,low,high;
    R style;
    double belts, outer, gap;

    explicit EnvelopeWeather(const universe::Planet& p)
        : seed(universe::SurfaceOffset(p.body.id)),style(p.Regime()),outer(p.ringOuter)
    {
        auto sample=[&](int i){ return universe::detail::UnitFromKey(p.body.id.value+90+i); };
        const double tilt=1.12*(sample(1)-0.5);
        const double opening=(0.18+0.46*sample(2))*(sample(3)<0.5 ? -1. : 1.);
        axis=V(std::sin(tilt),std::cos(tilt),0)*std::sqrt(1-opening*opening)+V(0,0,opening);
        const V east=glm::normalize(glm::cross(axis,V(0,0,1)));
        const double angle=6.283*sample(4), lat=1.2*sample(5)-0.6;
        storm=lat*axis+std::sqrt(1-lat*lat)*(east*std::cos(angle)+glm::cross(east,axis)*std::sin(angle));
        belts=12+44*sample(6);
        gap=0.69+0.18*sample(7);
        const double haze=glm::smoothstep(-0.3,1.4,std::log(std::max(0.001,p.flux))+sample(8));
        const double methane=sample(9);
        low=glm::mix(glm::mix(V(0.016,0.16,0.18),V(0.027,0.039,0.17),methane),V(0.22,0.065,0.023),haze);
        high=glm::mix(V(0.42,0.73,0.8),V(0.91,0.68,0.36),haze);
        if (p.type==universe::PlanetType::GasGiant)
        {
            low=glm::mix(V(0.22,0.065,0.024),V(0.078,0.117,0.15),sample(10));
            high=V(0.83,0.75,0.57);
        }
    }

    // The same radial optical depth profile is used by the camera and sun.
    double OpticalDepth(double r) const
    {
        if (r<=1.18 || r>=outer) return 0;
        const double u=(r-1.18)/(outer-1.18);
        const double depth=0.46+0.24*std::sin(19*u)+0.10*std::sin(127*u)+0.07*std::sin(260*u);
        return depth*glm::smoothstep(0.,0.19,u)*(1-glm::smoothstep(0.94,1.,u))
            *glm::smoothstep(0.012,0.028,std::abs(u-gap))*glm::smoothstep(0.002,0.011,std::abs(u-0.44));
    }

    double Sunlight(V n,V sun) const
    {
        const double mu=glm::dot(sun,axis);
        if (outer==0 || std::abs(mu)<1e-6) return 1;
        const double t=-glm::dot(n,axis)/mu;
        return t<=0 ? 1. : std::exp(-OpticalDepth(glm::length(n+t*sun))/std::abs(mu));
    }

    V Rings(V p,V sun,V background) const
    {
        if (outer==0) return background;
        const double z=-glm::dot(p,axis)/axis.z;
        if (glm::dot(p,p)<1 && z<0) return background;
        const V hit=p+V(0,0,z);
        const double tau=OpticalDepth(glm::length(hit));
        if (tau<=0) return background;
        const double shadow=glm::dot(hit,sun)<0 ? glm::smoothstep(0.99,1.01,glm::length(glm::cross(hit,sun))) : 1.;
        const double mu=glm::dot(axis,sun);
        const double light=0.008+shadow*(mu*axis.z>0 ? 1. : 0.31)*std::sqrt(std::abs(mu));
        return glm::mix(background,V(0.79,0.71,0.57)*light,1-std::exp(-tau/std::abs(axis.z)));
    }

    V Shade(V n,V sun,V view = V(0,0,1)) const
    {
        using universe::SurfaceNoise;
        const double lat=glm::dot(n,axis);
        const double broad=SurfaceNoise(n*3.2+seed,4);
        const double jet=lat+0.029*broad;
        const double shear=std::sin(jet*belts*0.63+seed.z)+0.42*std::sin(jet*belts*1.32+seed.x);
        const double angle=0.23*shear;
        V wind=n*std::cos(angle)+glm::cross(axis,n)*std::sin(angle)+axis*lat*(1-std::cos(angle));
        const V d=n-storm;
        const double r=glm::length(d+0.93*axis*glm::dot(d,axis));
        if (style==R::Vortices)
        {
            const double swirl=4.6*std::exp(-r*r*12.);
            const V displaced=d*std::cos(swirl)+glm::cross(storm,d)*std::sin(swirl);
            wind=glm::mix(storm+displaced,wind,glm::smoothstep(0.15,0.59,r));
        }
        const double cloud=SurfaceNoise(wind*11.+seed,5);
        double mix=0.44+0.26*std::sin(belts*jet+seed.y+0.55*cloud)+0.14*shear+0.21*cloud;
        if (style==R::Steam || style==R::Haze)
        {
            const double plume=SurfaceNoise(n*6.+glm::cross(n,axis)*(1.8*broad)+seed,6);
            mix=style==R::Steam ? 0.74+0.21*broad+0.22*plume : 0.4+0.28*lat+0.11*broad+0.076*plume;
        }
        if (style==R::Convection)
        {
            const double cells=SurfaceNoise(n*13.+seed+2.*broad,5);
            mix=0.11+0.24*broad+0.78*glm::smoothstep(0.02,0.52,cells+broad*0.64);
        }
        if (style==R::Vortices)
            mix=std::lerp(0.5+0.36*std::sin(62*r+cloud*3.)+0.3*cloud,0.56*mix+0.19+0.32*cloud,glm::smoothstep(0.13,0.38,r));
        const double mu=std::max(0.,glm::dot(n,sun));
        const V colour=glm::mix(low,high,glm::clamp(mix,0.,1.));
        const double facing = glm::clamp(glm::dot(n,view),0.,1.);
        return glm::mix(colour,high,0.36*std::pow(1-facing,3.))
              *(0.001+std::pow(mu,0.84)*(0.55+0.45*facing)*(0.08+0.92*Sunlight(n,sun)));
    }
};
} // namespace bhr::preview
