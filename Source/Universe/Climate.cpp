#include "Universe/Climate.h"
#include "Universe/SeaIce.h"

#include <glm/gtc/noise.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <numeric>

namespace bhr::universe {
namespace {
constexpr double pi = std::numbers::pi;
double Ramp(double a, double b, double x) { return glm::smoothstep(a, b, x); }

struct Declination
{
    double sine, cosine, tangent;

    explicit Declination(double angle = 0)
        : sine(std::sin(angle)), cosine(std::cos(angle)), tangent(std::tan(angle)) {}

    // Integrate the positive cosine of the solar zenith angle over one day.
    double Daylight(double sinLat,double cosLat,double tanLat) const
    {
        const double angle = std::acos(std::clamp(-tanLat*tangent,-1.,1.));
        return (angle*sinLat*sine+cosLat*cosine*std::sin(angle))/pi;
    }
};

Environment Blend(const Environment& a, const Environment& b, double t)
{
    return {std::lerp(a.temperature, b.temperature, t), std::lerp(a.moisture, b.moisture, t),
            std::lerp(a.ice, b.ice, t), std::lerp(a.formerIce, b.formerIce, t),
            std::lerp(a.relief, b.relief, t), std::lerp(a.runoff, b.runoff, t),
            std::lerp(a.rock, b.rock, t), std::lerp(a.coast, b.coast, t),
            std::lerp(a.seaIce, b.seaIce, t), std::lerp(a.snowCover, b.snowCover, t),
            glm::mix(a.iceDriftKm,b.iceDriftKm,t),
            {std::lerp(a.drainage.flow,b.drainage.flow,t),std::lerp(a.drainage.sediment,b.drainage.sediment,t),
             std::lerp(a.drainage.flour,b.drainage.flour,t)},
            std::lerp(a.lakeKm,b.lakeKm,t),std::lerp(a.lakeWeight,b.lakeWeight,t),
            std::lerp(a.bedChange,b.bedChange,t),std::lerp(a.iceVolume,b.iceVolume,t)};
}
} // namespace

Biome Habitat::Dominant() const
{
    return Biome(std::max_element(weights.begin(), weights.end()) - weights.begin());
}

DVec3 Habitat::Colour() const
{
    static const std::array<DVec3, size_t(Biome::Count)> colours{{
        {0.004,0.025,0.088}, {0.026,0.095,0.031}, {0.22,0.24,0.079}, {0.25,0.225,0.145},
        {0.83,0.94,1.0}, {0.15,0.28,0.34}, {0.058,0.19,0.061}, {0.43,0.144,0.063},
        {0.72,0.49,0.233}, {0.46,0.232,0.114}, {0.235,0.185,0.136}, {0.66,0.81,0.89},
        {0.021,0.105,0.077}}};
    DVec3 result(0);
    for (size_t i = 0; i < weights.size(); ++i) result += colours[i] * weights[i];
    return glm::mix(result,DVec3(0.76,0.84,0.93),env.snowCover*
                    (1-Weight(Biome::Ocean)-Weight(Biome::SeaIce)-Weight(Biome::Lake))*(1-0.72*Weight(Biome::Forest)));
}

Climate::Climate(const Star& star, const Satellite& body, const BodyTerrain& terrain, ClimateOptions options)
    : cells(width * height)
{
    const auto id = body.id.value;
    const double au = body.orbit.radiusKm * 1000 / kMetersPerAu;
    flux = star.luminositySolar / (au * au);
    const double phase = detail::UnitFromKey(id + 72) * 2 * pi;
    const double baseTilt = 12 + 19 * detail::UnitFromKey(id + 73);
    const double period = body.orbit.periodSeconds / 31557600.;
    const double mean = 255 * std::pow(flux, 0.25) - 273.15 + 29 + 8 * detail::UnitFromKey(id + 74) + options.warming;
    // Water availability is a seeded scenario, not evidence of a real ocean.
    water = std::clamp(options.water * (0.72 + 0.5 * detail::UnitFromKey(id + 75)), 0., 1.)
          * Ramp(-80, -35, mean) * (1 - Ramp(45, 95, mean));
    auto index = [](int x, int y) { return std::clamp(y, 0, height - 1) * width + (x + width) % width; };
    std::vector<double> land(cells.size()), vapour(cells.size()), next(cells.size());
    for (int y = 0; y < height; ++y)
    {
        const double lat = pi * ((y + 0.5) / height - 0.5);
        for (int x = 0; x < width; ++x)
        {
            const double lon = pi * ((x + 0.5) / height - 1);
            const DVec3 n(std::cos(lat) * std::sin(lon), std::sin(lat), std::cos(lat) * std::cos(lon));
            const int i = index(x,y);
            const auto t = terrain.SampleLevel(n, 1);
            land[i] = t.heightKm;
            auto& e = cells[i];
            e.rock = 0.5 + 0.5 * glm::perlin(n * 5. + DVec3(17 * detail::UnitFromKey(id), 8, 4));
            e.relief = t.uplift;
            vapour[i] = water * Ramp(-0.25, 0.25, -land[i]);
        }
    }

    // Advect water from seas under trade winds and midlatitude westerlies.
    // Condense on rising ground, leaving less moisture for the lee side.
    for (int pass = 0; pass < 44; ++pass)
    {
        for (int y = 0; y < height; ++y)
        {
            const double lat = std::abs((y + 0.5) / height - 0.5) * 180.;
            const double equatorial = 1-Ramp(4.,19.,lat);
            const double subsidence = Ramp(13.,25.,lat)*(1-Ramp(30.,43.,lat));
            const double frontal = Ramp(36.,52.,lat)*(1-Ramp(55.,71.,lat));
            const double west = Ramp(24., 37., lat) * (1 - Ramp(55., 70., lat));
            for (int x = 0; x < width; ++x)
            {
                const int i = index(x,y);
                auto wind = [&](const auto& f) {
                    return std::lerp(f[index(x+1,y)], f[index(x-1,y)], west);
                };
                const double up = std::max(0., land[i] - wind(land));
                const double incoming = 0.76 * wind(vapour) + 0.12 * (vapour[index(x,y-1)] + vapour[index(x,y+1)]);
                const double loss = std::clamp(0.036 + 0.094*up + 0.056*equatorial + 0.025*frontal,0.,0.8);
                next[i] = std::lerp(incoming * (1 - loss) + 0.016 * water * (1 - incoming), water, Ramp(-0.25, 0.25, -land[i]));
                const double recycling = water*(0.49*equatorial+0.16*frontal)*std::exp(-0.37*up);
                const double rain = incoming*(0.63+3.4*loss+0.32*west+0.45*equatorial)+recycling;
                cells[i].moisture = std::clamp(rain*(1-0.66*subsidence),0.,1.);
            }
        }
        vapour.swap(next);
    }

    std::vector<double> coldestSummer(land.size(), 1e6);
    // Integrate snow survival in chronological order. A future cold interval
    // cannot carve today's valleys. The tilt cycle is a seeded hypothesis.
    for (int age = 120; age >= 0; age -= 2)
    {
        const double time = options.epochKyr - age;
        tilt = baseTilt + 5 * std::sin(phase + 2 * pi * time / (41 * std::sqrt(period)));
        const double forcing = 4.5 * std::sin(phase + 2 * pi * time / 97.);
        // All latitude rows share this epoch's orbital geometry.
        constexpr int seasons = 24;
        std::array<Declination,seasons> sun;
        const double tiltSine = std::sin(glm::radians(tilt));
        for (int month=0; month<seasons; ++month)
        {
            const double dec = std::asin(tiltSine*std::sin(2*pi*month/seasons));
            sun[month] = Declination(dec);
        }
        for (int y = 0; y < height; ++y)
        {
            const double latitude = std::abs(std::sin(pi * ((y + 0.5) / height - 0.5)));
            // Mean daily insolation over a circular year, including polar
            // night and midnight sun. The spherical average is one quarter.
            const double phi = std::asin(latitude);
            const double tangent = std::tan(phi), cosine = std::cos(phi);
            double annual = 0;
            for (const auto& dec : sun)
                annual += dec.Daylight(latitude,cosine,tangent)/seasons;
            const double lowland = mean+forcing+235*(annual-0.25);
            const double summer = 0.76 * tilt * latitude * std::min(1.4, std::sqrt(period));
            for (int x = 0; x < width; ++x)
            {
                const int i = index(x,y);
                auto& e = cells[i];
                e.temperature = lowland;
                const double warm = lowland + summer - 6.2 * std::max(0., land[i]) - 4.0 * e.ice;
                const double snow = e.moisture * (1 - Ramp(-3., 5., warm)) * Ramp(-0.1, 0.45, land[i]);
                const double melt = 0.35 * Ramp(-2., 8., warm);
                e.ice = std::clamp(e.ice + 0.29 * snow - melt, 0., 1.);
                if (age > 0)
                {
                    coldestSummer[i] = std::min(coldestSummer[i], warm);
                    e.formerIce = std::max(e.formerIce, e.ice);
                }
                e.runoff = std::max(e.runoff, e.moisture * Ramp(0., 10., warm));
            }
        }
    }

    // Water can cross a filled saddle. Former ice only propagates down
    // the original bed, never uphill along a lake's spill path.
    Watershed network(land,width);
    std::vector<double> iceFlux(land.size());
    auto direction = [](int i) {
        const double lat = pi*((i/width+0.5)/height-0.5), lon = pi*((i%width+0.5)/height-1.);
        return DVec3(std::cos(lat)*std::sin(lon),std::sin(lat),std::cos(lat)*std::cos(lon));
    };
    auto survival = [&](int i) { return 1 - Ramp(3., 12., coldestSummer[i]); };
    for (int i : network.upstreamFirst)
    {
        if (land[i]<=0 || water<=0) continue;
        auto& e = cells[i];
        auto& reach = network.reaches[i];
        const int target = reach.receiver;
        const double area = std::cos(pi*((i/width+0.5)/height-0.5));
        // Route former sheet accumulation down the pre-fill bed. A dry
        // saddle can pass water after filling but cannot draw ice uphill.
        iceFlux[i] += e.formerIce*e.moisture*area;
        if (land[target]<land[i])
        {
            iceFlux[target] += iceFlux[i];
            if (land[target]<=0 && iceFlux[i]>0.035 && land[i]>0.18)
                outlets.push_back({direction(i),direction(target),iceFlux[i]});
        }
        const double melt = e.ice*Ramp(-8.,2.,e.temperature)*0.21;
        // Dry soils take up most of the rain before it reaches a river.
        const double rain = e.moisture*Ramp(0.16,0.72,e.moisture)*Ramp(-5.,6.,e.temperature);
        reach.water.flow += area*water*(rain+melt);
        reach.water.flour += area*water*melt;
        const double demand = area*(0.18+1.33*Ramp(-5.,32.,e.temperature))*(1-0.74*e.moisture);
        const double length = pi*body.radiusKm/height*std::hypot(i%width==target%width ? 0. : area,
                                                              i/width==target/width ? 0. : 1.);
        network.Transfer(i,demand,1-e.rock,length);
        e.drainage = reach.water;
        e.bedChange = reach.bedChange/area;
        e.runoff = std::max(e.runoff,reach.water.flow/(area+reach.water.flow));
        if (reach.basin<0 && land[target]<land[i])
            cells[target].formerIce = std::max(cells[target].formerIce,0.74*e.formerIce*survival(target));
    }

    for (size_t i=0;i<cells.size();++i)
    {
        const int basin = network.reaches[i].basin;
        if (basin<0) continue;
        const auto& pool = network.reaches[basin];
        if (pool.water.flow<=pool.evaporated) continue;
        cells[i].lakeKm = pool.spill;
        cells[i].lakeWeight = 1;
        cells[i].drainage = pool.water;
    }

    // Propagate former ice downslope from a connected catchment to the coast.
    const auto history = cells;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
        {
            const int i = index(x,y);
            auto& e = cells[i];
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                {
                    const int j = index(x+dx,y+dy);
                    const double rise = land[j] - land[i];
                    e.coast = std::max(e.coast, Ramp(0., 0.4, -land[j]));
                    e.relief = std::max(e.relief, Ramp(0.3, 2.4, std::abs(rise)));
                    e.formerIce = std::max(e.formerIce, history[j].formerIce * Ramp(0., 0.6, rise) * survival(i));
                    e.runoff = std::max(e.runoff, history[j].runoff * Ramp(0., 1., rise));
                }
        }
    // Seasonal survey, once per scenario. A mixed layer stores more heat
    // in deep water. Pairwise fluxes exchange heat only through wet edges.
    // Use the mean climate for perennial vegetation and the seasonal state
    // for snow and pack ice, so trees survive the winter.
    if (water>0)
    {
        std::vector<double> heat(land.size()), capacity(land.size()), depth(land.size());
        std::vector<detail::SeaIce> pack(land.size()), drift(land.size());
        // Corner streamfunction. Equal values along every coastline
        // prevent normal flow through land. A discrete curl then gives
        // zero net volume flux at each wet cell, even at the date line.
        std::vector<double> airMass(land.size());
        std::vector<double> stream(width*(height+1)), scratch(stream.size()), forcing(stream.size());
        auto corner = [](int x,int y) { return y*width+(x+width)%width; };
        for (int y=0;y<height;++y)
            for (int x=0;x<width;++x)
            {
                const int i=index(x,y);
                const double phi = pi*((y+0.5)/height-0.5);
                depth[i] = 5+15*Ramp(0.,1.5,-land[i]);
                capacity[i] = std::cos(phi)*depth[i]/5.;
                heat[i] = std::max(detail::SeaIce::freezing,cells[i].temperature);
                if (land[i]<0)
                {
                    pack[i].cover = 1-Ramp(-16.,detail::SeaIce::freezing,cells[i].temperature);
                    pack[i].volume = pack[i].cover;
                }

                const double lat = pi*(double(y)/height-0.5);
                // Alternating wind belts supply curl. Shallow ridges slow
                // the circulation, deep passages connect adjacent basins.
                const double lon = 2*pi*x/width;
                // Standing waves bend the jet around high land upwind.
                double barrier=0;
                for (int k=1;k<=20;++k)
                    barrier+=std::max(0.,land[index(x-k,y)])*(21-k)/210.;
                const double jet = lat+0.14*std::cos(lat)*std::sin(3*lon+phase+2*lat)
                                   +0.08*std::tanh(barrier)*std::sin(4*lon);
                // Prevailing winds import the temperature of the air mass
                // upstream. A zonal mean alone produces straight ice edges.
                const double source = jet+0.085*std::sin(5*lon-3*lat+phase)*std::cos(lat);
                const int upstream = index(x-5,int((source/pi+0.5)*height));
                airMass[i] = 0.73*(cells[upstream].temperature-cells[i].temperature);
                if (y==0 || land[i]>=0 || land[index(x-1,y)]>=0 ||
                    land[index(x,y-1)]>=0 || land[index(x-1,y-1)]>=0) continue;
                forcing[i] = std::sin(6*jet)*std::cos(lat)*(0.12+0.88*Ramp(0.,2.5,-land[i]));
            }
        for (int pass=0;pass<96;++pass)
        {
            for (int i=width;i<width*height;++i)
            {
                if (forcing[i]==0) continue;
                const int x=i%width, y=i/width;
                scratch[i]=forcing[i]+0.25*(stream[corner(x-1,y)]+stream[corner(x+1,y)]
                                           +stream[i-width]+stream[i+width]);
            }
            stream.swap(scratch);
        }
        // Limit the step by the largest outgoing fraction. Apply one
        // global multiplier to preserve the divergence-free curl.
        struct Flow { int from,to; double rate; };
        std::vector<Flow> currents;
        std::vector<double> outflow(land.size());
        double maxRate=0;
        auto edge = [&](int a,int b,double q) {
            if (q==0 || land[a]>=0 || land[b]>=0) return;
            if (q<0) std::swap(a,b);
            currents.push_back({a,b,std::abs(q)});
            outflow[a]+=std::abs(q)/std::cos(pi*((a/width+0.5)/height-0.5));
            maxRate=std::max(maxRate,outflow[a]);
        };
        for (int y=0;y<height;++y)
            for (int x=0;x<width;++x)
            {
                const int i=index(x,y);
                const double ne=stream[corner(x+1,y+1)];
                edge(i,index(x+1,y),ne-stream[corner(x+1,y)]);
                edge(i,index(x,y+1),stream[corner(x,y+1)]-ne);
            }
        const double step = 0.68/std::max(1e-9,maxRate);
        std::vector<double> area(height);
        for (int y=0;y<height;++y) area[y]=std::cos(pi*((y+0.5)/height-0.5));
        // A pulse of river water and its two suspended loads spread
        // through connected wet cells. Keep mass per cell during transport.
        std::vector<DVec3> plume(land.size(),DVec3(0)), transport(land.size(),DVec3(0));
        for (size_t i=0;i<land.size();++i)
        {
            const auto& r = network.reaches[i].water;
            if (land[i]<=0) plume[i] = {r.flow,r.sediment,r.flour};
        }
        for (int pass=0;pass<8;++pass)
        {
            for (const auto& [a,b,q] : currents)
            {
                const DVec3 fluxOut = plume[a]*(q*step/area[a/width]);
                transport[a] -= fluxOut;
                transport[b] += fluxOut;
            }
            for (size_t i=0;i<land.size();++i)
            {
                if (land[i]>0) continue;
                plume[i] += transport[i];
                transport[i] = DVec3(0);
                const auto mixed = plume[i]/area[i/width];
                auto& r = cells[i].drainage;
                r.flow += mixed.x/8;
                r.sediment += mixed.y/8;
                r.flour += mixed.z/8;
                cells[i].bedChange += 0.20*mixed.y+0.04*mixed.z;
                plume[i] *= DVec3(1,0.80,0.96);
            }
        }
        // The curl has no net divergence, but differences between opposing
        // face velocities stretch the pack along one axis and compress it
        // along the other. Use the zonal component of the strain rate.
        std::vector<double> stretch(land.size());
        for (int y=0;y<height;++y)
            for (int x=0;x<width;++x)
            {
                auto east = [&](int u){ return stream[corner(u,y+1)]-stream[corner(u,y)]; };
                auto north = [&](int v){ return stream[corner(x,v)]-stream[corner(x+1,v)]; };
                const int i = index(x,y);
                if (land[i]>=0) continue;
                stretch[i] = 6*step*std::abs(east(x+1)-east(x))/area[y];
                // Average opposing face fluxes and convert cell widths to km.
                // Store world vectors for continuity through the longitude seam.
                const double lon = pi*((x+0.5)/height-1);
                const double lat = pi*((y+0.5)/height-0.5);
                const DVec3 right(std::cos(lon),0,-std::sin(lon));
                const DVec3 up(-std::sin(lat)*std::sin(lon),area[y],-std::sin(lat)*std::cos(lon));
                cells[i].iceDriftKm = (right*(east(x)+east(x+1))+up*((north(y)+north(y+1))/area[y]))
                                    *(3*step*pi*body.radiusKm/height);
            }
        for (int m=0;m<48;++m)
        {
            const Declination sun(std::asin(std::sin(glm::radians(tilt))
                                      *std::sin(2*pi*(m+options.season+1)/12)));
            std::fill(next.begin(),next.end(),0.);

            // Several short transport steps keep the Courant number bounded
            // while letting boundary currents carry heat between latitude bands.
            for (int substep=0;substep<6;++substep)
            {
                for (const auto& flow : currents)
                {
                    const auto [a,b,q] = flow;
                    const double energy = q*step*heat[a];
                    next[a]-=energy;
                    next[b]+=energy;
                    const double cover = q*step*pack[a].cover;
                    const double volume = q*step*pack[a].volume;
                    drift[a].cover-=cover/area[a/width];
                    drift[b].cover+=cover/area[b/width];
                    drift[a].volume-=volume/area[a/width];
                    drift[b].volume+=volume/area[b/width];
                }
                for (size_t i=0;i<land.size();++i)
                {
                    heat[i]+=next[i]/capacity[i];
                    pack[i].cover=std::clamp(pack[i].cover+drift[i].cover,0.,1.);
                    pack[i].volume=std::max(0.,pack[i].volume+drift[i].volume);
                    next[i]=0;
                    drift[i]={};
                }
            }
            for (int y=0;y<height;++y)
            {
                const double phi = pi*((y+0.5)/height-0.5);
                const double seasonal = 61*std::sin(phi)*sun.sine;
                // Scale the scenario's mean 2.4 K albedo feedback by daily
                // insolation. There is no shortwave feedback in polar night.
                const double reflection = 2.4*4*flux*sun.Daylight(std::sin(phi),std::cos(phi),std::tan(phi));
                for (int x=0;x<width;++x)
                {
                    const int i=index(x,y);
                    const double equilibrium = cells[i].temperature+seasonal+airMass[i];
                    if (land[i]>=0)
                    {
                        const double warm = equilibrium-6.2*land[i];
                        cells[i].snowCover = std::clamp(cells[i].snowCover+
                            0.41*cells[i].moisture*(1-Ramp(-3.,2.,warm))-0.16*std::max(0.,warm),0.,1.);
                        continue;
                    }
                    auto exchange = [&](int j,double rate) {
                        if (land[j]>=0 || i==j) return;
                        const double transfer = rate*std::min(capacity[i],capacity[j])*(heat[j]-heat[i]);
                        next[i]+=transfer;
                        next[j]-=transfer;
                    };
                    exchange(index(x+1,y),0.04);
                    exchange(index(x,y+1),0.04);
                    const double response = std::min(0.32,1-std::exp(-period/(2.8+7.2*Ramp(0.,1.5,-land[i]))));
                    const double delta = equilibrium-heat[i]-reflection*pack[i].cover;
                    // Conductive cooling slows as the insulating layer grows.
                    const double exposed = delta<0 ? 1-pack[i].cover+pack[i].cover/(1+5*pack[i].Thickness()) : 1.;
                    next[i]+=response*capacity[i]*delta*exposed;
                }
            }
            for (size_t i=0;i<land.size();++i)
            {
                if (land[i]>=0) continue;
                heat[i]+=next[i]/capacity[i];
                pack[i].Equilibrate(heat[i],depth[i]);
                pack[i].OpenLeads(stretch[i]);
            }
        }
        for (size_t i=0;i<cells.size();++i)
        {
            cells[i].seaIce = land[i]<0 ? pack[i].cover : 1-Ramp(-10.,-1.8,cells[i].temperature);
            // Fine terrain can uncover water inside a coarse coastal land
            // cell. Extend the neighbouring pack instead of painting its
            // entire shoreline with a zero-thickness ice rim.
            cells[i].iceVolume = pack[i].volume;
            if (land[i]<0) continue;
            const int x = int(i)%width, y = int(i)/width;
            detail::SeaIce coast;
            int count = 0;
            for (int v=-1;v<=1;++v)
                for (int u=-1;u<=1;++u)
                {
                    const int j = index(x+u,y+v);
                    if (land[j]>=0) continue;
                    coast.cover += pack[j].cover;
                    coast.volume += pack[j].volume;
                    ++count;
                }
            if (count)
            {
                cells[i].seaIce = coast.cover/count;
                cells[i].iceVolume = coast.volume/count;
            }
            else cells[i].iceVolume = cells[i].seaIce;
        }
    }
    for (int y : {0, height - 1})
    {
        Environment pole{};
        for (int x = 0; x < width; ++x) pole = Blend(pole, cells[index(x,y)], 1. / (x + 1));
        for (int x = 0; x < width; ++x) cells[index(x,y)] = pole;
    }
}

Habitat Climate::Classify(Environment e, TerrainSample t, double available)
{
    e.temperature -= 6.2 * std::max(0.f, t.heightKm);
    const double wet = Ramp(0.24, 0.69, e.moisture);
    const double warm = Ramp(-5., 14., e.temperature);
    const double relief = std::max(e.relief, double(t.uplift));
    const double shelf = 1 - Ramp(0.12, 1.2, std::abs(t.heightKm));
    const double winter = 1 - Ramp(-5., 3., e.temperature);
    const double water = Ramp(0., 0.25, available);
    // Normalize the spill elevation separately from the wet mask so one
    // lake keeps the same free surface across the interior of the basin.
    if (e.lakeWeight>0)
    {
        const double level = e.lakeKm/e.lakeWeight;
        // Restrict the spill plane to the basin interior. Outside the
        // survey support the limit falls below the bed, avoiding a sharp
        // cell boundary where the detailed terrain cuts through the rim.
        e.lakeKm = level*Ramp(0.05,0.72,e.lakeWeight);
        e.lakeBankKm = e.lakeKm;
        if (e.lakeKm<=t.heightKm || water==0) e.lakeKm=0;
    }
    else e.lakeKm=0;
    Habitat h{e};
    double left = 1;
    auto assign = [&](Biome b, double fraction) {
        const double w = left * std::clamp(fraction, 0., 1.);
        h.weights[size_t(b)] = w;
        left -= w;
    };
    const double ocean = water*(1-Ramp(-0.12,0.08,t.heightKm));
    const double frozen = e.seaIce<0 ? 1-Ramp(-10.,-1.8,e.temperature) : e.seaIce;
    assign(Biome::Lake,e.lakeKm>0 ? water : 0.);
    assign(Biome::SeaIce,ocean*frozen);
    assign(Biome::Ocean,ocean*(1-frozen)/std::max(1e-12,left));
    assign(Biome::Glacier, water * e.ice * winter);
    assign(Biome::Fjord, water * Ramp(0.16, 0.7, e.formerIce) * (1 - e.ice) * e.coast * shelf * relief);
    assign(Biome::Barren, 1 - water);
    assign(Biome::Tundra, 1 - warm);
    assign(Biome::Karst, wet * Ramp(0.51, 0.75, e.rock) * Ramp(9., 19., e.temperature));
    assign(Biome::Canyon, relief * Ramp(0.12, 0.55, e.runoff) * (1 - wet));
    assign(Biome::Dunes, (1 - wet) * (1 - relief) * Ramp(0.25, 0.6, e.rock));
    assign(Biome::Mesa, (1 - wet) * Ramp(0.08, 0.48, relief + 0.4 - e.rock * 0.4));
    assign(Biome::Forest, wet);
    assign(Biome::Grassland, 1);
    return h;
}

Habitat Climate::Sample(DVec3 n, TerrainSample terrain) const
{
    const double x = (std::atan2(n.x,n.z) / pi + 1) * height - 0.5;
    const double y = std::clamp((std::asin(std::clamp(n.y, -1., 1.)) / pi + 0.5) * height - 0.5, 0., height - 1.);
    const int i = int(std::floor(x)), j = int(y);
    auto row = [&](int r) {
        return Blend(cells[r * width + (i + width) % width], cells[r * width + (i + width + 1) % width], x - i);
    };
    return Classify(Blend(row(j), row(std::min(height - 1,j+1)), y - j), terrain, water);
}

} // namespace bhr::universe
