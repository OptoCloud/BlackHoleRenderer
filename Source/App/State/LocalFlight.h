#pragma once

#include "Utils/PhysicalConstants.h"
#include "App/FlightModel.h"
#include "Universe/NearStars.h"
#include "Universe/Units.h"
#include "Universe/UniverseNav.h"

namespace bhr::localflight {

using Body = FlightModel::LocalBody;

// The live system is stationary at epoch zero. Select a child only inside
// its Hill sphere, with a wider exit boundary to avoid switching every frame.
inline Body Select(const UniverseNav& nav, const BlackHoleParams& hole,
                   const universe::NearStarField* field, uint64_t previous)
{
    Body home{nav.HoleRelative(),hole.mass,hole.OuterHorizon(),0,"HOLE"};
    if (!field || !field->Host().id) return home;
    const auto& star=field->Host();
    const double pc=nav.UnitsPerPc(), metre=pc/universe::kMetersPerPc;
    const DVec3 radial=nav.GalaxyToTierMatrix()*(nav.GalaxyModelPositionPc()-field->HostPositionPc())*pc;
    if (glm::length(radial)>universe::kSystemRangePc*pc) return home;
    const double solar=units::kGeomMetres*metre;
    const double kg=solar/physical::kSolarMassKg;
    Body host{radial,star.massSolar*solar,star.radiusSolar*physical::kSolarRadiusKm*1000*metre,star.id,"STAR"};
    Body best=host;
    double closest=1;
    for (const auto& planet : field->Planets(star.id))
    {
        const auto child=[&](const universe::Satellite& sat,const Body& parent,const char* name) {
            const double km=1000*metre;
            Body b{parent.radial-sat.orbit.PositionKm(0)*km,sat.massKg*kg,sat.radiusKm*km,sat.id.value,name};
            const double hill=universe::HillRadius(sat.orbit.radiusKm*km,b.mu,parent.mu);
            const double limit=std::max(1.1*b.radius,hill*(previous==b.id ? 1. : .85));
            const double score=glm::length(b.radial)/limit;
            if (score<closest) { best=b; closest=score; }
            return b;
        };
        const Body primary=child(planet.body,host,"PLANET");
        for (const auto& moon : planet.moons) child(moon,primary,"MOON");
    }
    return best;
}

// A one-second input targets 2.5 percent of local circular speed
// near the surface. Restore authority if approaching faster than we can stop.
inline double Authority(const Body& b,const DVec3& mom,double thrust,double rate)
{
    const double r=glm::length(b.radial);
    if (!(r>0 && b.radius>0 && b.mu>0)) return 1;
    constexpr double fullAuthorityRadii = 24;
    constexpr double speedFractionPerSecond = .025;
    constexpr double minThrottle = 1e-6;
    const double height=std::max(0.,r-b.radius);
    if (height>=fullAuthorityRadii*b.radius) return 1;
    const double closing=std::max(0.,-glm::dot(mom,b.radial)/r);
    const double stop=closing*closing/(2*std::max(height,.001*b.radius));
    const double fine=speedFractionPerSecond*std::sqrt(b.mu/r)/rate;
    const double blend=std::clamp(height/(fullAuthorityRadii*b.radius),0.,1.);
    const double factor=std::clamp(std::max(fine,stop)/thrust,minThrottle,1.);
    return std::pow(factor,1-blend*blend*(3-2*blend));
}

inline bool Orbit(const FlightModel& f)
{
    const auto& b=f.local;
    const double r=glm::length(b.radial);
    if (!f.gravity || f.course.Active() || r<=b.radius || !(b.mu>0)) return false;
    const auto h=glm::cross(b.radial,f.mom);
    const double h2=glm::dot(h,h);
    if (!b.id)
        return f.seeded && -f.p.x<1 && h2>b.mu*r*.01;
    // Reject a radial fall or surface-crossing ellipse even when E < 0.
    const double energy=.5*glm::dot(f.mom,f.mom)-b.mu/r;
    if (energy>=0) return false;
    const double e=std::sqrt(std::max(0.,1+2*energy*h2/(b.mu*b.mu)));
    const double peri=h2/(b.mu*(1+e));
    return peri>b.radius*(f.bound ? 1. : 1.002);
}

} // namespace bhr::localflight
