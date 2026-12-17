#include "App/OrbitalMaps.h"
#include "Tools/EnvelopeWeather.h"
#include "Tools/OrbitalSurface.h"
#include "Tools/RockProvinces.h"
#include "Utils/Log.h"

#include <chrono>
#include <cstring>
#include <numbers>
#include <optional>

namespace bhr {

OrbitalMaps::Map OrbitalMaps::Bake(universe::Star star, universe::Planet planet, bool satellite,
                                   DVec3 sun, unsigned size)
{
    using Type = universe::PlanetType;
    const auto start = std::chrono::steady_clock::now();
    Map result{planet.body.id, std::vector<uint32_t>(1+size*size/2)};
    result.pixels[0] = size;
    const bool dry = planet.type == Type::Arid;
    const double level = size == width ? 2. : 1.;
    std::optional<preview::WorldSurface> surface;
    std::optional<preview::MoonSurface> crust;
    std::optional<preview::RockProvinces> rock;
    std::optional<preview::EnvelopeWeather> weather;
    const std::filesystem::path cache{};
    if (dry || planet.type == Type::Temperate)
    {
        universe::ClimateOptions options;
        if (dry) options.water = 0;
        surface.emplace(star,planet.body,level,cache,options,0.,0.);
    }
    else if (satellite || planet.type == Type::Airless || planet.type == Type::Ice)
    {
        crust.emplace(planet.body,level,cache);
        if (!satellite) rock.emplace(planet);
    }
    else weather.emplace(planet);

    // Sample at texel centres. Bake with the local normal as viewer so
    // the preview camera's +Z limb and specular highlights cannot rotate
    // across the world. The actual ray selects the visible hemisphere.
    constexpr double tau = 2*std::numbers::pi;
    for (unsigned y=0; y<size/2; ++y)
    {
        const double lat = tau*((y+.5)/size-.25);
        for (unsigned x=0; x<size; ++x)
        {
            const double lon = tau*((x+.5)/size-.5);
            const DVec3 n(std::cos(lat)*std::sin(lon),std::sin(lat),std::cos(lat)*std::cos(lon));
            DVec3 light;
            if (surface)
            {
                const double mu = glm::dot(n,sun);
                light = mu>0 ? preview::OrbitalSurface(n,sun,dry,*surface,n)*mu : DVec3(0);
            }
            else if (weather) light = weather->Shade(n,sun,n);
            else if (rock) light = rock->Shade(n,sun,*crust,n);
            else light = crust->Shade(n,sun);
            uint32_t rgb = 0;
            for (int k=0; k<3; ++k)
            {
                const double value = std::isfinite(light[k]) ? std::clamp(light[k],0.,4.) : 0.;
                rgb |= static_cast<uint32_t>(std::sqrt(value)*127.5+.5) << (8*k);
            }
            result.pixels[1+y*size+x] = rgb;
        }
    }
    LOG_INFO("Orbital map {} width {} ready in {} ms",planet.body.id.value,size,
             std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-start).count());
    return result;
}

bool OrbitalMaps::Update(const universe::NearStarField& field, const universe::NearStarBuffer& set)
{
    bool changed = false;
    if (m_pending.valid())
    {
        if (m_pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
        try
        {
            auto ready = m_pending.get();
            for (const auto& body : set.bodies)
                if (body.id == ready.id)
                {
                    // Upgrade in place, even when the other slot has left view.
                    auto& first = m_maps[0];
                    const bool keepFirst = first.id==set.bodies[0].id || first.id==set.bodies[1].id;
                    const unsigned slot = m_maps[1].id==ready.id || (first.id!=ready.id && keepFirst) ? 1 : 0;
                    m_maps[slot] = std::move(ready);
                    changed = true;
                    break;
                }
        }
        catch (const std::exception& e) { LOG_WARN("Orbital map failed: {}", e.what()); }
    }
    for (unsigned size : {128u,width})
        for (const auto& body : set.bodies)
        {
            if (!body.id.Valid() || body.apparent < (size==width ? .045 : .006)) continue;
            const auto found = std::find_if(m_maps.begin(),m_maps.end(),[&](const Map& m){ return m.id==body.id; });
            if (found!=m_maps.end() && found->pixels[0]>=size) continue;
            const auto* info = set.stars.data()+8*body.record;
            const DVec3 sun = glm::normalize(DVec3(info[5],info[6],info[7]));
            const auto& host = field.Host();
            for (const auto& p : field.Planets(host.id))
            {
                const bool satellite = p.body.id != body.id;
                const auto moon = std::find_if(p.moons.begin(),p.moons.end(),[&](const auto& m){ return m.id==body.id; });
                if (satellite && moon==p.moons.end()) continue;
                universe::Planet source = p;
                if (satellite) { source.body = *moon; source.type = universe::PlanetType::Airless; }
                m_pending = std::async(std::launch::async,Bake,host,std::move(source),satellite,sun,size);
                return changed;
            }
        }
    return changed;
}

void OrbitalMaps::Write(const universe::NearStarBuffer& set, void* dst, unsigned firstWord, Residency& resident) const
{
    auto* base = static_cast<unsigned char*>(dst)+set.StarOffset();
    for (unsigned i=0; i<m_maps.size(); ++i)
    {
        const auto& map = m_maps[i];
        if (!map.id.Valid()) continue;
        for (const auto& body : set.bodies)
        {
            if (body.id != map.id) continue;
            const unsigned offset = firstWord+i*words;
            const float tag = -static_cast<float>(offset);
            std::memcpy(base+(8*body.record+4)*4,&tag,4);
            const auto version = map.id.value ^ map.pixels[0];
            if (resident[i]==version) continue;
            std::memcpy(base+offset*4,map.pixels.data(),map.pixels.size()*4);
            resident[i]=version;
        }
    }
}

} // namespace bhr
