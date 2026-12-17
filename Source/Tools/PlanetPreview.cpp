#include "Utils/PhysicalConstants.h"
#include "Tools/OrbitalSurface.h"
#include "Tools/PreviewParallel.h"
#include "Tools/PreviewAir.h"
#include "Tools/PlanetPortrait.h"
#include "Assets/ImageWriter.h"
#include "Atmosphere/AtmoMath.h"
#include "Atmosphere/BinReduce.h"
#include "Atmosphere/Derive.h"
#include "Atmosphere/Presets.h"
#include "Universe/PlanetSystem.h"
#include "Universe/BodyTerrain.h"
#include "Tools/CoastTerrain.h"
#include "Tools/MoonSurface.h"
#include "Tools/Flight.h"
#include "Tools/Twilight.h"
#include "Tools/CloudDeck.h"

#include <CLI/CLI.hpp>
#include <fmt/format.h>
#include <glm/gtc/noise.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
#include "Universe/SurfaceNoise.h"

namespace {

using V = glm::dvec3;
using bhr::preview::WorldSurface;
using bhr::preview::MoonSurface;
using namespace bhr::atmo;
using namespace bhr::universe;

using bhr::preview::Air;

V PlanetRay(V xy, V sun, const Air& air, bool desert, V sky, const WorldSurface& landform)
{
    const double r = air.radius, outer = r + air.top;
    const double impact2 = glm::dot(xy, xy);
    if (impact2 >= outer * outer) return sky;
    const double entry = std::sqrt(outer * outer - impact2);
    const bool hit = impact2 < r * r;
    const double end = hit ? std::sqrt(r * r - impact2) : -entry;
    V light = sky;
    if (hit)
    {
        const V n = (xy + V(0, 0, end)) / r;
        const double mu = glm::dot(n, sun);
        light = bhr::preview::OrbitalSurface(n, sun, desert, landform) * (air.Sun(0, mu) * std::max(0.0, mu) + V(0.00055));
    }
    const double ds = (entry - end) / 48;
    for (int j = 0; j < 48; ++j)
    {
        const V p = xy + V(0, 0, end + (j + 0.5) * ds);
        const double length = glm::length(p);
        const double h = length - r;
        const auto& layer = air.layers[air.Row(h)];
        const V halfT = glm::exp(-layer.extinction * (0.5 * ds));
        const V beam = air.Sun(h, glm::dot(p, sun) / length);
        light = halfT * (halfT * light + beam * layer.source * (std::numbers::pi * ds));
    }
    return light;
}

V Pixel(V p, const WorldSurface& landform, const std::optional<MoonSurface>& moon, V sun, const Air& air, bool desert)
{
    // Orthographic portrait. Rotate the sightline to place the moon above the limb.
    if (moon)
    {
        const V delta = (p - V(1.52, 0.63, 0)) * (air.radius / moon->body.radiusKm);
        const double d2 = glm::dot(delta, delta);
        if (d2 < 1)
        {
            const V n = delta + V(0, 0, std::sqrt(1 - d2));
            return moon->Shade(n, sun);
        }
    }
    const auto hash = detail::IdMix(uint64_t((p.x + 8) * 600) * 65537 + uint64_t((p.y + 8) * 600));
    V sky(0.00009, 0.00014, 0.00032);
    if ((hash & 1023) == 0) sky += V(0.55, 0.72, 1) * (0.012 + 0.00048 * ((hash >> 10) & 255));
    return PlanetRay(p * air.radius, sun, air, desert, sky, landform);
}

// A local coastal landscape. Coordinates are east, up and forward in km.
struct Coast
{
    const Air& air;
    V seed, sun, moonDir;
    double solarRadius, lunarRadius, moonDistance = 0;
    bool eclipse, sunset, closeup, panorama;
    double glaciation = 0;
    bool beach = false;
    bhr::preview::CoastTerrain terrain;
    bhr::preview::Twilight twilight;
    V ambientSky{0};
    bhr::preview::CloudDeck clouds;

    Coast(const Air& atmosphere, const Planet& planet, const std::string& view, double sunHeight, std::string_view region, const WorldSurface& world)
        : air(atmosphere), seed(SurfaceOffset(planet.body.id)), eclipse(view == "eclipse" || view == "corona" || view == "panorama"),
          sunset(view == "sunset"), closeup(view == "corona"), panorama(view == "panorama"), terrain(region, world)
    {
        beach=terrain.Automatic() && world.patchKm<0.01;
        if (terrain.Automatic()) glaciation = terrain.Location(0, 0).habitat.Weight(Biome::Glacier);
        const double elevation = glm::radians(sunHeight);
        const double azimuth = glm::radians(eclipse ? 0.0 : sunset ? 0.9 : -31.0);
        sun = V(std::sin(azimuth) * std::cos(elevation), std::sin(elevation), std::cos(azimuth) * std::cos(elevation));
        if (sunset || view == "day" || view == "eclipse") terrain.Build(planet.body.id.value, !air.dry && !air.ice && !air.methane, sun);
        if ((sunset || view == "day") && !air.dry && !air.methane && region != "dunes"
            && (!terrain.Automatic() || world.climate.Water() > 0.01))
            clouds.Build(seed, sun, air.ice, terrain.Automatic() ? terrain.Location(0, 0).habitat.env.moisture : 0.55);
        if (sunset || view == "day")
        {
            twilight.Build(air.spectral, sun, air.ice ? 0.72 : 0.13);
            ambientSky = twilight.Sample(glm::normalize(V(0.6, 0.56, 1))).sky;
        }
        solarRadius = std::asin(bhr::physical::kSolarRadiusKm / planet.body.orbit.radiusKm);
        const double r = air.radius;
        // Choose the smallest apparent moon capable of totality.
        lunarRadius = std::numbers::pi;
        for (const auto& moon : planet.moons)
        {
            const double d = std::sqrt(moon.orbit.radiusKm * moon.orbit.radiusKm - r * r * (1 - sun.y * sun.y)) - r * sun.y;
            const double radius = std::asin(moon.radiusKm / d);
            if (radius < solarRadius || radius >= lunarRadius) continue;
            lunarRadius = radius;
            moonDistance = d;
        }
        moonDir = sun;
        if (eclipse && moonDistance > 0)
        {
            twilight.Build(air.spectral, sun, 0., {solarRadius, std::sin(lunarRadius) * moonDistance, moonDistance});
            ambientSky = twilight.Sample(V(0, 1, 0)).sky;
        }
    }

    // Artistic solar corona in solar radii. Bend the filaments with distance
    // and use short arches rooted at pairs of points on the photosphere.
    V Corona(V ray, double angle) const
    {
        if (angle < solarRadius) return V(50000);
        const double r = angle / solarRadius;
        if (r > 16) return V(0);
        const double a = std::atan2(ray.y * sun.z - ray.z * sun.y, ray.x);
        const double bend = a + 0.37 * std::log(r) * std::sin(2 * a + 0.7) + 0.14 * std::sin(3 * a - r * 0.8);
        const V field(std::cos(bend), std::sin(bend), std::log(r) * 0.48);
        const double plume = SurfaceNoise(field * 3.4 + seed, 5);
        const double wisps = SurfaceNoise(field * 13.0 + seed, 4);
        const double strands = SurfaceNoise(field * V(58, 58, 7) + seed, 3);
        const double density = std::exp(1.5 * plume + 0.62 * wisps + 0.29 * strands);
        const double pos = (r - 1) * (air.corona.size() - 1) / 15.;
        const size_t k = std::min(size_t(pos), air.corona.size() - 2);
        const double profile = std::lerp(air.corona[k], air.corona[k + 1], pos - k) / air.corona.front();
        V glow = V(6.) * density * profile * glm::smoothstep(0., 6., 16 - r);
        if (r < 1.8)
        {
            for (double centre : {-2.42, -1.37, -1.26, -0.12, 0.31, 0.78, 1.04, 2.32})
            {
                const double u = (a - centre + (r - 1) * 0.32 * std::cos(centre * 7)) * (1.9 + 0.66 * std::sin(8 * centre));
                const double d = std::hypot(u, r - 1);
                const double arch = (d - 0.19 - 0.09 * std::sin(centre * 12) - 0.026 * wisps - 0.015 * strands) / 0.016;
                glow += V(6.0, 0.22, 0.12) * std::exp(-arch * arch + 1.5 * strands + wisps);
            }
        }
        return glow;
    }

    V Sky(V ray) const
    {
        const double angle = std::acos(glm::clamp(glm::dot(ray, sun), -1., 1.));
        if (!eclipse)
        {
            const auto c = twilight.Sample(ray);
            V result = c.sky + (angle < solarRadius ? 1 / (std::numbers::pi * solarRadius * solarRadius) : 0.) * c.disc;
            return clouds.Render(ray, result, c.high, c.low, ambientSky);
        }
        const auto c = twilight.Sample(ray);
        V light = c.sky;
        if (glm::dot(ray, moonDir) < std::cos(lunarRadius))
            light += c.disc * Corona(ray, angle) / twilight.Exposure();
        return light;
    }

    V Landscape(double x, double y, bool reflection=false) const
    {
        const auto hit = terrain.Trace(x, y);
        const auto object = terrain.Object(x,y);
        if (object.z > 0 && (hit.depth == 0 || object.z <= hit.depth))
        {
            const double lit = terrain.Visibility(x*object.z, object.z, y*object.z+terrain.Model().Eye(), sun);
            const V light = eclipse ? V(0) : air.Sun(0.1,sun.y)*std::max(0.,sun.y)*lit;
            return glm::mix(V(object.colour) * (ambientSky * 1.24 + light),
                            ambientSky, 1 - std::exp(-object.z * 0.00046));
        }
        if (hit.depth > 0)
        {
            V n = glm::normalize(V(-hit.dx, hit.up, -hit.dz));
            const V q = seed + V(x * hit.depth, hit.height, hit.depth) * 0.075;
            const double rock = SurfaceNoise(q, 5) + 0.28 * SurfaceNoise(6.0 * q, 4);
            const double snow = air.dry || air.methane ? 0. : glm::smoothstep(37., 65.,
                hit.height + rock * 19 - 32 * (1 - n.y) + (air.ice ? 55 : 0));
            const V forest = glm::mix(V(0.018, 0.048, 0.036), V(0.14, 0.118, 0.10),
                                      glm::smoothstep(20., 52., hit.height + rock * 15));
            const V fallback = glm::mix(air.dry ? V(0.39, 0.15, 0.064) : forest, V(0.78, 0.89, 1), snow) * (0.91 + rock * 0.24);
            const auto local = terrain.Automatic() ? terrain.Location(x * hit.depth, hit.depth) : WorldSurface::Point{};
            const auto stream = terrain.Stream(x*hit.depth,hit.depth);
            const bool sea = terrain.Automatic() && local.ground.heightKm <= 0 && !air.dry && local.habitat.Weight(Biome::Barren)<0.99;
            const bool lake = local.habitat.env.lakeKm>0;
            if (lake || sea || (!beach && stream.flow > 85 && n.y > 0.94 && local.valleyIce < 0.1))
            {
                const double wave = 0.045 * rock + 0.023 * SurfaceNoise(q * V(14,1,53),3);
                const V r = glm::normalize(V(x + 0.5*wave, std::abs(y + wave), 1));
                const auto& river = local.habitat.env.drainage;
                const double fresh = lake ? 1. : river.flow/(river.flow+2.);
                const V tint = sea || lake ? glm::mix(river.Colour(1),river.Colour(0),fresh) : stream.Colour(0);
                if (reflection) return Sky(r);
                const V reflected = sea && y<0 ? Landscape(r.x/r.z,r.y/r.z,true) : Sky(r);
                return glm::mix(tint * (ambientSky * 1.5 + (eclipse ? V(0) : air.Sun(0.1,sun.y)*std::max(0.,sun.y))), reflected, 0.025 + 0.76 * std::exp(-7 * r.y));
            }
            const V base = terrain.Automatic() ? WorldSurface::Cliff(local,n,rock,WorldSurface::Material(local,1-n.y,rock))
                : terrain.Model().kind == bhr::preview::Region::Kind::Fjord
                ? terrain.Cliffs().Rock(V(x * hit.depth, hit.height, hit.depth), n, rock, air.ice)
                : terrain.Model().Albedo(hit.height, rock, 1 - n.y, fallback, x * hit.depth, hit.depth);
            const double shade = std::max(0., glm::dot(n, sun)) * terrain.Visibility(x * hit.depth, hit.depth, hit.height, sun);
            const V direct = eclipse ? V(0) : air.Sun(0.1, sun.y) * 1.45;
            const V ambient = ambientSky * 1.6;
            return glm::mix(base * (ambient + direct * shade) * terrain.CoverShade(x*hit.depth,hit.depth), ambientSky, 1 - std::exp(-hit.depth * 0.00046));
        }
        return Sky(glm::normalize(V(x, std::max(0., y), 1)));
    }

    V Sample(double u, double v) const
    {
        if (panorama)
        {
            const double a = u * 2 * std::numbers::pi;
            const double el = glm::radians((v + 0.25) * 90);
            const V ray(std::sin(a) * std::cos(el), std::sin(el), std::cos(a) * std::cos(el));
            if (el >= 0) return Sky(ray);
            // Sample a continuous ocean across the panorama seam. Schlick
            // reflectance for an air/water interface with n = 1.333.
            const V q = seed + ray * (4. / (0.03 - ray.y));
            const double wave = SurfaceNoise(q, 5);
            const double slope = 0.013 - 0.18 * ray.y;
            const V normal = glm::normalize(V(slope * wave, 1, slope * SurfaceNoise(q + 18., 4)));
            const V reflected = glm::reflect(ray, normal);
            const double cosine = std::clamp(-glm::dot(ray, normal), 0., 1.);
            const double fresnel = WorldSurface::WaterFresnel(cosine);
            return Sky(V(reflected.x, std::abs(reflected.y), reflected.z)) * fresnel;
        }
        if (closeup)
        {
            const double scale = 7.8 * solarRadius;
            return Sky(glm::normalize(sun + scale * (V(u, 0, 0) + V(0, sun.z, -sun.y) * v)));
        }
        const double scale = eclipse ? 0.43 : 0.66;
        const double x = u * scale, y = (v + 0.13) * scale;
        if (terrain.Automatic()) return Landscape(x, y - (beach ? 0.20 : 0.068) - 0.12 * glaciation);
        if (terrain.Model().Land()) return Landscape(x, y - (terrain.Model().kind == bhr::preview::Region::Kind::Glacier ? 0.235 : 0.11));
        if (y > 0) return Landscape(x, y);
        const double d = 1 / (0.026 - y);
        const V q = V(x * d * 3, d * 6, 1) + seed;
        const double ripple = SurfaceNoise(q, 5);
        const double wave = SurfaceNoise(q * 2.6, 4);
        const double roughness = 0.007 - 0.085 * y;
        if (air.dry) return air.layers.front().diffuse * V(3.6, 1.8, 0.95) * (0.85 + ripple * 0.2 + 0.10 * wave);
        const V reflected = Landscape(x + roughness * wave, std::abs(y + roughness * ripple * 2));
        const V water = eclipse ? ambientSky * 0.1 : (sunset ? ambientSky * 0.22 : air.layers.front().diffuse) *
            (air.methane ? V(0.16, 0.09, 0.05) : terrain.Basin() * 7.5);
        if (air.ice) return glm::mix((sunset ? ambientSky : air.layers.front().diffuse * 4.0) * (1 + 0.27 * ripple), reflected, 0.42);
        return glm::mix(water, reflected, 0.72 * std::exp(5 * y)) * (0.93 + 0.24 * ripple);
    }
};

} // namespace

int main(int argc, char** argv)
{
    CLI::App app{"Render a generated planet or a reference terrain study"};
    std::string raster="auto";
    app.add_option("--raster",raster,"Flight terrain backend")->check(CLI::IsMember({"auto","cpu","vulkan"}));
    int index = -1;
    app.add_option("--planet",index,"Orbit number from 1, or 0 for the reference terrain")->check(CLI::Range(0,8));
    uint64_t seed = 42;
    int width = 1440;
    double phase = 72, span = 2.24;
    bool desert = false;
    std::string output, view = "orbit", climate = "clear";
    std::string region = "auto", locate;
    app.add_option("--locate", locate, "Find a naturally occurring biome");
    ClimateOptions options;
    app.add_option("--season", options.season)->check(CLI::Range(0,11));
    app.add_option("--epoch-kyr", options.epochKyr)->check(CLI::Range(-1000, 1000));
    app.add_option("--warming", options.warming)->check(CLI::Range(-100., 100.));
    app.add_option("--water", options.water)->check(CLI::Range(0., 2.));
    app.add_option("--region", region)->check(CLI::IsMember({"coast", "fjord", "karst", "outback", "canyon", "dunes", "mars", "glacier", "auto"}));
    double altitude = 1, pitch = 45, bearing = 0, endAltitude = 0.002;
    int frames = 1, streamTiles = 0;
    double endPitch = 0;
    auto* finalPitch = app.add_option("--end-pitch", endPitch)->check(CLI::Range(-90.,90.));
    app.add_option("--altitude", altitude)->check(CLI::Range(0.001,100000.));
    app.add_option("--end-altitude", endAltitude)->check(CLI::Range(0.001,100000.));
    app.add_option("--pitch", pitch)->check(CLI::Range(-90.,90.));
    app.add_option("--bearing", bearing)->check(CLI::Range(-360.,360.));
    app.add_option("--stream-tiles",streamTiles,"Flight tile budget including pending loads")->check(CLI::Range(64,4096));
    app.add_option("--frames", frames)->check(CLI::Range(1,10000));
    double sunHeight = 0;
    auto* elevation = app.add_option("--sun-height", sunHeight)->check(CLI::Range(-5., 85.));
    app.add_option("--air", climate)->check(CLI::IsMember({"clear", "arctic", "humid", "volcanic", "mars", "titan"}));
    std::string cache = (std::filesystem::temp_directory_path() / "BlackHoleTerrain").string();
    double longitude = 0, latitude = 0;
    app.add_option("--cache", cache);
    app.add_option("--longitude", longitude)->check(CLI::Range(-180., 180.));
    app.add_option("--latitude", latitude)->check(CLI::Range(-90., 90.));
    app.add_option("--view", view)->check(CLI::IsMember({"orbit", "moon", "planet", "flight", "biomes", "day", "sunset", "eclipse", "corona", "panorama"}));
    app.add_option("--seed", seed);
    app.add_option("--width", width)->check(CLI::Range(64, 8192));
    app.add_option("--phase", phase, "Sun angle from the viewer in degrees")->check(CLI::Range(0., 175.));
    app.add_option("--span", span, "Frame height in planet radii")->check(CLI::Range(0.025, 3.0));
    app.add_flag("--desert", desert, "Use Mars air and dry terrain");
    app.add_option("-o,--output", output)->required();
    CLI11_PARSE(app, argc, argv);
    if (view!="flight" && raster!="auto")
    {
        fmt::print(stderr,"--raster requires --view flight\n");
        return 1;
    }
    if (desert && view != "orbit")
    {
        fmt::print(stderr, "The coastal views require the ocean preset.\n");
        return 1;
    }

    if (streamTiles && view != "flight")
    {
        fmt::print(stderr,"--stream-tiles requires --view flight.\n");
        return 1;
    }
    Star star{};
    star.id = seed;
    const bool reference = index==0 || (index<0 && (view!="orbit" || desert || app.count("--air")));
    const auto system = reference ? ReferencePlanets(star) : GeneratePlanets(star);
    if (index>int(system.size()))
    {
        fmt::print(stderr,"Seed {} has {} planets. Select 1 through {}.\n",seed,system.size(),system.size());
        return 1;
    }
    const size_t slot = reference ? 2 : index>0 ? index-1 : detail::IdMix(seed ^ 0x2047abULL)%system.size();
    const auto& planet = system.at(slot);
    if (!reference)
    {
        fmt::print("Seed {} orbit {}/{} {} radius {:.0f} km, {:.3f} AU, {:.3f} Earth flux, {} moons\n",
                   seed,slot+1,system.size(),bhr::preview::PlanetLabel(planet.type),planet.body.radiusKm,
                   planet.body.orbit.radiusKm*1000/kMetersPerAu,planet.flux,planet.moons.size());
        constexpr std::array regimes{"rock","melt","basalt","highlands","iron","frost","fractured ice",
                                     "steam","haze","convection","jets","vortices"};
        fmt::print("Surface {}{}\n",regimes[size_t(planet.Regime())],planet.ringOuter>0 ? " with rings" : "");
        if (planet.type==PlanetType::Arid) climate="mars";
        if (view!="orbit" && view!="moon" && planet.type!=PlanetType::Arid && planet.type!=PlanetType::Temperate)
        {
            fmt::print(stderr,"This planet has only an orbital model.\n");
            return 1;
        }
    }
    const double angle = glm::radians(phase);
    const V sun = glm::normalize(V(1, 0.52, 0)) * std::sin(angle) + V(0, 0, std::cos(angle));
    if (desert || region == "mars") climate = "mars";
    if (climate == "mars") options.water = 0;
    desert = climate == "mars";
    if (!elevation->count()) sunHeight = view == "sunset" ? 1.6 : (view == "day" || view == "flight") ? 36.0 : view == "panorama" ? 35.0 : 7.2;
    const double detailLevel = std::clamp(std::log2(width * 0.88 / (64 * (view == "biomes" ? 2.3 : span))), 1., 8.);
    if (!reference && view=="orbit" && planet.type!=PlanetType::Temperate && planet.type!=PlanetType::Arid)
        return bhr::preview::PlanetPortrait(planet,detailLevel,cache).Render(width,span,sun,output);
    const bool local = view == "day" || view == "sunset" || view == "eclipse";
    WorldSurface landform(star, planet.body, local && region == "auto" ? 8. : detailLevel,
                                cache, options, glm::radians(longitude), glm::radians(latitude));
    fmt::print("Ice channels {}\n",landform.channels.axes.size());
    if (!locate.empty() && (!landform.Locate(locate, longitude, latitude) || region != "auto"))
    {
        fmt::print(stderr, "No suitable site found. Use --region auto and a biome available on this world.\n");
        return 1;
    }
    if (view == "flight")
    {
        if (region != "auto") return 1;
        if (!finalPitch->count()) endPitch = pitch;
        if (streamTiles) landform.terrain.StartStreaming(streamTiles,landform.centre);
        std::unique_ptr<bhr::preview::TerrainRaster> gpu;
        if (raster!="cpu")
        {
            try
            {
                const auto shaders=std::filesystem::absolute(argv[0]).parent_path()/"Shaders"/"Planet";
                gpu=std::make_unique<bhr::preview::TerrainRaster>(width,shaders);
            }
            catch (const std::exception& e)
            {
                fmt::print(stderr,"Vulkan terrain unavailable: {}\n",e.what());
                if (raster=="vulkan") return 1;
            }
        }
        fmt::print("Terrain raster: {}\n",gpu ? "Vulkan" : "CPU");
        bhr::preview::Flight::Grove grove;
        for (int i=0; i<frames; ++i)
        {
            if (streamTiles && i) landform.terrain.AdvanceStreaming();
            const double t = frames == 1 ? 0 : double(i)/(frames-1);
            const double km = std::exp(std::lerp(std::log(altitude),std::log(endAltitude),t));
            const auto path = frames == 1 ? output : fmt::format("{}-{:05}.png",output,i);
            fmt::print("Flight {:.6f},{:.6f} at {:.6f} km -> {}\n",latitude,longitude,km,path);
            bhr::preview::Flight camera(landform,width,km,glm::radians(std::lerp(pitch,endPitch,t)),glm::radians(bearing),glm::radians(sunHeight));
            try
            {
                if (!camera.Render(planet.body.id.value,path,grove,gpu.get())) return 1;
            }
            catch (const std::exception& e)
            {
                fmt::print(stderr,"Flight render failed: {}\n",e.what());
                return 1;
            }
            if (streamTiles) fmt::print("Terrain tiles {} resident, {} pending, {} generated\n",
                landform.terrain.ResidentTiles(),landform.terrain.PendingTiles(),landform.terrain.GeneratedTiles());
        }
        return 0;
    }
    std::optional<MoonSurface> lunar;
    if (view == "moon" && planet.moons.empty())
    {
        fmt::print(stderr, "This planet has no moons.\n");
        return 1;
    }
    if ((view == "moon" || view == "orbit") && !planet.moons.empty())
    {
        const auto& moon = planet.moons.front();
        const double level = view == "moon" ? detailLevel : std::max(1.,detailLevel - 2);
        lunar.emplace(moon, level, cache);
    }
    const V focus = landform.centre, right = landform.east, up = landform.north;
    const auto here = landform.At(focus, WorldSurface::cellKm).habitat;
    fmt::print("Flux {:.3f}, tilt {:.1f}, {} at {:.2f},{:.2f}: {:.1f} C, moisture {:.2f}, ice {:.2f}, former {:.2f}\n",
               landform.climate.Flux(), landform.climate.TiltDegrees(), biomeNames[size_t(here.Dominant())],
               latitude, longitude, here.env.temperature, here.env.moisture, here.env.ice, here.env.formerIce);
    if (local && region == "auto" && climate == "clear")
    {
        if (here.env.temperature < -5) climate = "arctic";
        else if (here.env.temperature > 19 && here.env.moisture > 0.64) climate = "humid";
    }
    Air air(planet.body, climate, -sun.z);
    const Coast coast(air, planet, view, sunHeight, region, landform);
    air.Diffuse(coast.sun.y);
    if (coast.eclipse && coast.moonDistance == 0)
    {
        fmt::print(stderr, "No moon can cover the sun at this seed.\n");
        return 1;
    }
    if (coast.eclipse)
        fmt::print("Apparent moon/sun radius ratio {:.3f} at {:.0f} km\n", coast.lunarRadius / coast.solarRadius, coast.moonDistance);
    const int height = view == "panorama" ? width / 4 : view == "biomes" ? width / 2 : width * 9 / 16;
    std::vector<uint8_t> pixels(width * height * 3);
    bhr::preview::PreviewFor(height,[&](int y) {
        for (int x = 0; x < width; ++x)
        {
            const V centre(0.60, std::max(0.08, 0.96 - span * 0.5), 0);
            V rgb(0);
            for (double dx : {0.25, 0.75})
                for (double dy : {0.25, 0.75})
                {
                    const V p = centre + V(x + dx - width * 0.5, height * 0.5 - y - dy, 0) * (span / height);
                    if (view == "biomes")
                    {
                        const double a = ((x + dx) / width - 0.5) * 2 * std::numbers::pi;
                        const double b = (0.5 - (y + dy) / height) * std::numbers::pi;
                        const V n(std::sin(a) * std::cos(b), std::sin(b), std::cos(a) * std::cos(b));
                        rgb += 0.25 * landform.At(n, landform.radius * std::numbers::pi / height).habitat.Colour();
                        continue;
                    }
                    if (view == "moon" || view == "planet")
                    {
                        const V q = p - centre;
                        const double z2 = 1 - glm::dot(q, q);
                        if (z2 <= 0) continue;
                        const V n = right * q.x + up * q.y + focus * std::sqrt(z2);
                        rgb += 0.25 * (view == "moon" ? lunar->Shade(n, sun)
                            : bhr::preview::OrbitalSurface(n, sun, desert, landform, focus) * std::max(0., glm::dot(n, sun)));
                        continue;
                    }
                    rgb += 0.25 * (view == "orbit" ? Pixel(p, landform, lunar, sun, air, desert)
                                                 : coast.Sample(coast.panorama ? (x + dx) / width - 0.5 : (p.x - centre.x) / span, (p.y - centre.y) / span));
                }
            for (int b = 0; b < 3; ++b)
            {
                const double linear = std::max(0., rgb[b]);
                const double mapped = view == "sunset" ? 1 - std::exp(-3.9 * std::pow(linear, 1.23))
                                                      : 1 - std::exp(-2.9 * linear);
                pixels[3 * (width * y + x) + b] = uint8_t(255 * std::pow(mapped, 1 / 2.2) + 0.5);
            }
        }
    });
    fmt::print("Seed {}: planet {:.0f} km, {} moons\n", seed, air.radius, planet.moons.size());
    fmt::print("New tiles: {} planet, {} lunar\n", landform.terrain.GeneratedTiles(),
               lunar ? lunar->terrain.GeneratedTiles() : 0);
    if (bhr::WritePngRgb8(output, width, height, pixels.data())) return 0;
    fmt::print(stderr, "Cannot write {}\n", output);
    return 1;
}
