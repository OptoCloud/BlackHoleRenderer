#pragma once

#include "Utils/PhysicalConstants.h"
#include "Universe/PlanetSystem.h"
#include "Tools/MoonSurface.h"
#include "Universe/SurfaceNoise.h"

namespace bhr::preview {

// Large basins survive at distances where individual crater tiles cannot
// resolve the rim. Flooded floors and ejecta share the impact coordinate.
struct RockProvinces
{
    using V=glm::dvec3;
    using Regime=universe::SurfaceRegime;
    struct Basin { V centre; double radius, freshness; };
    std::array<Basin,9> basins{};
    Regime regime;
    double hot;
    V seed;
    V solarFactor;

    // Ratio of thermal radiance to a unit Lambert reflector at normal
    // incidence. For a solar twin, F_lambda = pi B_lambda(Tsun) (Rsun/d)^2.
    static V VisibleExponent() { return V(14387.77)/V(0.63,0.54,0.46); }
    static V SolarFactor(double flux)
    {
        constexpr double radiusAU=physical::kSolarRadiusKm/(physical::kMetersPerAu/1000);
        return (glm::exp(VisibleExponent()/5772.)-1.)/(flux*radiusAU*radiusAU);
    }
    V Thermal(double kelvin) const
    {
        if (kelvin<400) return V(0);
        return 0.88*solarFactor/(glm::exp(VisibleExponent()/kelvin)-1.);
    }

    explicit RockProvinces(const universe::Planet& p)
        : regime(p.Regime()),hot(p.SubstellarK()),seed(universe::SurfaceOffset(p.body.id)),
          solarFactor(regime==Regime::Melt ? SolarFactor(p.flux) : V(0))
    {
        auto random=[&](size_t i){ return universe::detail::UnitFromKey(p.body.id.value+130+i); };
        for (size_t i=0;i<basins.size();++i)
        {
            const double y=2*random(i*4)-1, r=std::sqrt(1-y*y);
            const double theta=6.283185307179586*random(i*4+1);
            basins[i]={{r*std::sin(theta),y,r*std::cos(theta)},
                       (0.23+0.25*random(i*4+2))/(1+0.46*i),random(i*4+3)};
        }
    }

    // A cooling parcel with dT/dt proportional to -T^4. Elapsed time
    // is measured in units of the initial radiative cooling time.
    static double Cooling(double start,double elapsed)
    {
        return start/std::cbrt(1+3*elapsed);
    }

    struct Lava { double fraction, crust; V emission; };

    Lava MoltenSurface(V n,V sun,V q,double broad,double veins,double fine) const
    {
        using universe::SurfaceNoise;
        const double incidence=glm::dot(n,sun);
        const double equilibrium=hot*std::sqrt(std::sqrt(std::max(0.,incidence)));
        const double fracture=SurfaceNoise(q*5.3+seed,4)+0.19*veins+0.035*fine;
        const double seams=1-glm::smoothstep(0.006,0.045,std::abs(fracture));
        const double low=0.67*broad+0.54*veins+0.12*fine;
        const double pools=1-glm::smoothstep(-0.24,0.03,low);
        const double open=std::max(pools,seams);
        const double fraction=glm::smoothstep(1450.,1840.,equilibrium-120*low);
        const double exposed=fraction*std::lerp(open,1.,0.42*glm::smoothstep(1700.,2100.,equilibrium));

        // Deep flow can carry heat under insulating crust. Approximate
        // travel from the hot hemisphere toward one evening limb. The
        // axis and circulation strength are proxies, not a spin solution.
        const V axis=glm::normalize(V(0.45*std::sin(seed.x),1,0.45*std::cos(seed.z)));
        const double downstream=glm::dot(n,glm::cross(sun,axis));
        const double reach=glm::smoothstep(1750.,2050.,hot)*glm::smoothstep(0.12,0.84,downstream);
        const double distance=std::max(0.,0.45-incidence);
        const double flow=reach*(1-glm::smoothstep(0.38,0.75,distance+0.17*glm::clamp(broad,-1.,1.)));
        // A fresh break exposes deeper, hotter material than a pool.
        const double interior=Cooling(hot,distance*std::lerp(0.27,0.085,seams));
        const double vents=flow*std::max(seams,0.48*pools)*glm::smoothstep(1360.,1620.,interior);
        const double cover=std::max(exposed,vents);
        const double fresh=std::lerp(equilibrium,std::max(equilibrium,interior),0.34);
        const double skin=Cooling(equilibrium,0.19*fraction*(1-open));
        const V surface=glm::mix(Thermal(skin),Thermal(fresh),exposed);
        // Small exposure lift for incandescent detail only.
        return {cover,fraction,1.24*glm::mix(surface,Thermal(interior),vents)};
    }

    V Shade(V n,V sun,const MoonSurface& crust,V view = V(0,0,1)) const
    {
        using universe::SurfaceNoise;
        const double incidence=glm::dot(n,sun);
        const double mu=std::max(0.,incidence);
        if (mu<=0 && (regime!=Regime::Melt || hot<=1750 || incidence<=-0.47)) return V(0.00025);
        const V q=n+0.042*V(SurfaceNoise(n*4.+seed,3),SurfaceNoise(n*5.-seed,3),0.);
        const double broad=SurfaceNoise(q*1.84+seed,6);
        const double veins=SurfaceNoise(q*7.3-seed,5);
        const double fine=SurfaceNoise(n*78.+seed,3);
        Lava lava{0,0,V(0)};
        if (regime==Regime::Melt) lava=MoltenSurface(n,sun,q,broad,veins,fine);
        if (mu<=0) return V(0.00025)+lava.emission;
        const auto sample=crust.terrain.Sample(n);
        // Retain the terrain's geometric shading, replacing lunar dust.
        const double light=crust.Shade(n,sun,sample).x/std::max(0.02,double(sample.material));
        const double flood=1-glm::smoothstep(-0.12,0.06,broad+0.23*veins+0.035*sample.heightKm);
        double floor=0, rim=0, rays=0, shading=0;
        if (regime!=Regime::FracturedIce)
            for (const auto& b : basins)
            {
                const V d=(n-b.centre)/b.radius;
                const double r=glm::length(d);
                if (r>3.8) continue;
                const double edge=r-1+0.052*veins+0.028*fine;
                const double e=std::exp(-edge*edge*175.);
                floor=std::max(floor,1-glm::smoothstep(-0.28,0.04,edge));
                rim+=e;
                shading+=e*edge*6.*glm::dot(d,sun);
                if (r>1)
                {
                    const double radial=SurfaceNoise(d*(19./r)+seed,4);
                    rays+=glm::smoothstep(0.12,0.68,radial)*b.freshness*b.freshness
                         *(1-glm::smoothstep(1.,3.8,r));
                }
            }
        V rock;
        if (regime==Regime::FracturedIce || regime==Regime::Frost)
        {
            const double line=std::abs(SurfaceNoise(q*2.4+seed,3)+0.046*veins);
            const double cracks=(1-glm::smoothstep(0.004,0.028,line))*glm::smoothstep(-0.42,0.19,broad);
            const double frost=glm::smoothstep(-0.12,0.43,broad+0.52*std::abs(n.y)+0.16*veins);
            rock=glm::mix(V(0.102,0.088,0.082),V(0.69,0.81,0.93),frost);
            if (regime==Regime::FracturedIce)
                rock=glm::mix(glm::mix(V(0.37,0.41,0.45),V(0.8,0.86,0.87),frost),
                              V(0.19,0.084,0.034),0.79*cracks);
        }
        else if (regime==Regime::Basalt)
            rock=glm::mix(V(0.26,0.223,0.196),V(0.039,0.042,0.051),std::max(flood,floor));
        else if (regime==Regime::Iron)
            rock=glm::mix(V(0.075,0.049,0.042),V(0.42,0.186,0.083),
                          glm::smoothstep(-0.37,0.29,broad+0.58*veins-0.4*floor));
        else
            rock=glm::mix(V(0.42,0.42,0.395),V(0.093,0.104,0.118),0.8*floor+0.19*flood);
        const double texture=std::clamp(0.92+0.38*veins+0.44*fine+0.25*rim+0.12*sample.heightKm,0.25,1.75);
        V result=(rock*texture+V(0.25*rays))*std::max(0.,light+0.63*shading);
        if (regime==Regime::Melt)
        {
            const double melt=lava.fraction;
            const V basalt=glm::mix(V(0.081,0.074,0.069),V(0.15,0.13,0.11),flood);
            const V old=(basalt*texture+V(0.055*rays))*std::max(0.,light+0.4*shading);
            const V crustRock=V(0.029,0.026,0.025)*texture*mu;
            const V solid=glm::mix(old,crustRock,lava.crust);
            // Rough silicate reflection. GGX with Smith masking, in the
            // same pi-normalized units as the diffuse component.
            const V half=glm::normalize(sun+view);
            const double nh=std::max(0.,glm::dot(n,half));
            const double a=glm::clamp(0.46+0.13*broad+0.12*veins,0.32,0.62);
            const double den=1+(a*a-1)*nh*nh;
            auto mask=[a](double x){ return x+std::sqrt(a*a+(1-a*a)*x*x); };
            const double fresnel=0.04+0.96*std::pow(1-glm::dot(view,half),5.);
            const double glint=fresnel*a*a*mu/(den*den*mask(mu)*mask(glm::dot(n,view)));
            const V liquid=V(0.025,0.016,0.011)*mu*(1+0.36*veins)+V(glint);
            result=glm::mix(solid,liquid,melt)+lava.emission;
        }
        return result;
    }
};
} // namespace bhr::preview
