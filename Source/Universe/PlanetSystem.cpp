#include "Utils/PhysicalConstants.h"
#include "Universe/PlanetSystem.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bhr::universe {
namespace {

constexpr double tau = 2.0 * std::numbers::pi;
constexpr double stableMoonFraction = 0.4; // prograde orbit as a fraction of the Hill radius

double Sample(ObjectId id, uint64_t stream)
{
    return detail::UnitFromKey(id.value + stream);
}

Satellite Body(ObjectId id, double radius, double density, double distance, double parentMass)
{
    const double mass = (2.0 * tau / 3.0) * radius * radius * radius * density * 1e9;
    const double period = tau * std::sqrt(distance * distance * distance / (physical::kGravityKm * (parentMass + mass)));
    return {id, radius, mass, {distance, period, tau * Sample(id, 4), 0.12 * (Sample(id, 5) - 0.5)}};
}

} // namespace

double VisibleDisc(double source, double occultor, double separation)
{
    if (separation >= source + occultor) return 1;
    if (separation <= std::abs(occultor - source))
        return occultor >= source ? 0 : 1 - (occultor * occultor) / (source * source);
    const double centre = (separation * separation + source * source - occultor * occultor) / (2 * separation);
    auto segment = [](double r, double x) {
        return r * r * std::acos(std::clamp(x / r, -1., 1.)) - x * std::sqrt(std::max(0., r * r - x * x));
    };
    return std::clamp(1 - (segment(source, centre) + segment(occultor, separation - centre))
                         / (std::numbers::pi * source * source), 0., 1.);
}

DVec3 Orbit::PositionKm(double seconds) const
{
    const double a = phaseRad + tau * (std::remainder(seconds, periodSeconds) / periodSeconds);
    const double y = radiusKm * std::sin(a);
    return {radiusKm * std::cos(a), y * std::cos(inclinationRad), y * std::sin(inclinationRad)};
}

std::vector<Planet> ReferencePlanets(const Star& star)
{
    const double mass = star.massSolar * physical::kSolarMassKg;
    const double temperate = std::max((kMetersPerAu / 1000) * std::sqrt(double(star.luminositySolar)),
                                      12.0 * physical::kSolarRadiusKm * star.radiusSolar);
    std::vector<Planet> planets;
    const uint32_t count = 4 + detail::IdMix(star.id) % 4;
    for (uint32_t i = 0; i < count; ++i)
    {
        const auto id = MakeObjectId(Kind::Planet, Tier::System, {}, i, star.id);
        const double distance = temperate * std::pow(1.85, double(i) - 2) * (0.92 + 0.16 * Sample(id, 0));
        const double r = 4700 + 3200 * Sample(id, 1);
        Planet planet{Body(id, r, 4300 + 1700 * Sample(id, 2), distance, mass), {}};
        const double hill = HillRadius(distance,planet.body.massKg,mass);
        // Outside the fluid Roche limit for these densities, inside the prograde stability limit.
        const uint32_t moons = 1 + detail::IdMix(id.value) % 3;
        double orbit = r * (7 + 6 * Sample(id, 3));
        for (uint32_t j = 0; j < moons && orbit < stableMoonFraction * hill; ++j)
        {
            const auto moon = MakeObjectId(Kind::Moon, Tier::Body, {}, j, id.value);
            const double size = r * (0.16 + 0.11 * Sample(moon, 1)) / (1 + j);
            planet.moons.push_back(Body(moon, size, 3000 + 800 * Sample(moon, 2), orbit, planet.body.massKg));
            orbit *= 3.5;
        }
        planets.push_back(planet);
    }
    return planets;
}

double Planet::SubstellarK() const
{
    // Radiative equilibrium at normal incidence, with little heat
    // transport. Use a dark silicate Bond albedo for the bare-rock study.
    return std::pow(1361.*0.88*flux/5.670374419e-8,0.25);
}

SurfaceRegime Planet::Regime() const
{
    using R=SurfaceRegime;
    const double history=Sample(body.id,55);
    if (type==PlanetType::Airless)
    {
        if (SubstellarK()>1450) return R::Melt;
        if (flux<0.12 && history<0.68) return R::Frost;
        if (history<0.32) return R::Basalt;
        return history<0.65 ? R::Iron : R::Highlands;
    }
    if (type==PlanetType::Ice) return history<0.58 ? R::FracturedIce : R::Frost;
    if (type==PlanetType::Steam) return R::Steam;
    if (!Envelope()) return R::Rock;
    if (type==PlanetType::GasGiant) return history<0.55 ? R::Jets : R::Vortices;
    if (flux>3 && history<0.68) return R::Haze;
    if (history<0.3) return R::Convection;
    if (history<0.68) return R::Vortices;
    return R::Jets;
}

std::vector<Planet> GeneratePlanets(const Star& star)
{
    constexpr double au = kMetersPerAu/1000;
    const double mass = physical::kSolarMassKg*star.massSolar;
    const double light = std::sqrt(double(star.luminositySolar));
    const auto disk = ObjectId{detail::IdMix(star.id ^ 0xe63af419ULL)};
    // The starting radius and spacing belong to the disk. No orbit is
    // reserved for an Earth analogue. Growth and migration are proxies.
    const double inner = std::max(6.*physical::kSolarRadiusKm*star.radiusSolar,au*light*0.032);
    double distance = inner*std::exp(3.45*Sample(disk,1));
    const double solids = Sample(disk,2);
    const uint32_t count = 2+uint32_t(Sample(disk,3)*7);
    std::vector<Planet> planets;
    for (uint32_t i=0;i<count;++i)
    {
        const auto id = MakeObjectId(Kind::Planet,Tier::System,{},i,star.id);
        if (i) distance *= 1.58+1.21*Sample(id,12);
        if (distance>60*au*std::max(1.,light)) break;
        const double formation = distance*std::exp(3.6*std::pow(Sample(id,13),8));
        const double flux = std::pow(au*light/distance,2);
        const bool icy = formation>2.7*au*light;
        const double growth = Sample(id,14)+0.29*(solids-0.5);
        const double size = Sample(id,15);
        double radius = 1800+8100*std::pow(size,0.76);
        double density = (icy ? 2400 : 4100)+1700*Sample(id,16)+900*size;
        // Binding energy per unit mass scales with density times R^2.
        // A volatile-rich core can retain a light envelope at lower flux.
        const double binding = density/5514*std::pow(radius/6371,2);
        const double exposure = flux/std::max(0.07,binding);
        const double inventory = Sample(id,17)+(icy ? 0.36 : 0.);
        PlanetType type;
        if (icy && growth>0.875 && star.massSolar>0.38)
        {
            type=PlanetType::GasGiant;
            radius=45500+29500*size;
            density=480+1320*Sample(id,16);
        }
        else if (icy && growth>0.63)
        {
            type=PlanetType::IceGiant;
            radius=20500+10000*size;
            density=1150+920*Sample(id,16);
        }
        else if (growth>0.48 && size>0.32 && exposure<95*growth)
        {
            type=PlanetType::SubNeptune;
            radius=11600+8500*size;
            density=1400+2100*Sample(id,16);
        }
        else if (exposure>65 || binding<0.15 || inventory<0.11) type=PlanetType::Airless;
        else if (flux>1.35 && inventory>0.54 && exposure<23) type=PlanetType::Steam;
        else if (inventory<0.39 || flux>1.35 || exposure>4) type=PlanetType::Arid;
        else type=flux<0.53 ? PlanetType::Ice : PlanetType::Temperate;
        Planet p{Body(id,radius,density,distance,mass),{},type,formation,flux};
        const double hill = HillRadius(distance,p.body.massKg,mass);
        // A disrupted icy satellite can leave a dense disk inside the
        // fluid Roche limit. Keep rings well inside the stable satellite zone.
        if (p.Envelope() && flux<0.32 && Sample(id,56)<0.28)
        {
            const double limit=std::min({2.65,2.44*std::cbrt(density/930.),0.3*hill/radius});
            if (limit>1.6) p.ringOuter=limit*(0.85+0.14*Sample(id,57));
        }
        double orbit = radius*(5.5+5*Sample(id,18));
        const int moons = int(Sample(id,19)*(p.Envelope() ? 6. : 2.35));
        for (int j=0;j<moons && orbit<stableMoonFraction*hill;++j)
        {
            const auto moon = MakeObjectId(Kind::Moon,Tier::Body,{},j,id.value);
            const double r = std::min(3000.,radius*0.22)*(0.09+0.91*Sample(moon,1))/(1+j);
            p.moons.push_back(Body(moon,r,1900+1500*Sample(moon,2),orbit,p.body.massKg));
            orbit *= 3.4;
        }
        planets.push_back(std::move(p));
    }
    return planets;
}

} // namespace bhr::universe
