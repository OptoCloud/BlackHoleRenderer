#pragma once

#include "Universe/Climate.h"
#include "Universe/Perlin.h"
#include "Universe/SurfaceNoise.h"
#include "Tools/Glacier.h"
#include "Tools/Desert.h"
#include "Tools/Shore.h"
#include "Tools/IceChannels.h"

#include <glm/gtc/noise.hpp>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace bhr::preview {

// The same body-fixed field drives the atlas, globe and local tangent patch.
struct WorldSurface
{
    using V = glm::dvec3;
    using Biome = universe::Biome;
    struct Point
    {
        universe::TerrainSample ground;
        universe::Habitat habitat;
        double valleyIce = 0, fracture = 0, moraine = 0;
        Desert deposit{};
        Shore shore{};
        IceChannels::Wall wall{};
        double BankHeight() const { return ground.heightKm-habitat.env.lakeBankKm; }
    };
    bool Submerged(const Point& p) const
    {
        return climate.Water()>0.01 && p.ground.heightKm<=p.habitat.env.lakeKm;
    }

    double SurfaceKm(const Point& p) const
    {
        return Submerged(p) ? p.habitat.env.lakeKm : p.ground.heightKm;
    }

    universe::BodyTerrain terrain;
    universe::Climate climate;
    IceChannels channels;
    Glacier glacier;
    double radius;
    V centre, east, north, offset;
    double eyeKm;
    static constexpr double cellKm = 0.08;
    double patchKm=cellKm;

    WorldSurface(const universe::Star& star, const universe::Satellite& body, double lod,
                 const std::filesystem::path& cache, universe::ClimateOptions options, double lon, double lat)
        : terrain(body, universe::Geology::Plates, lod, cache), climate(star, body, terrain, options),
          channels(climate,terrain,body.radiusKm,body.id.value),
          glacier(double(body.id.value % 6283) * 0.001), radius(body.radiusKm), centre(std::cos(lat) * std::sin(lon), std::sin(lat), std::cos(lat) * std::cos(lon)),
          east(std::cos(lon), 0, -std::sin(lon)), north(glm::cross(centre, east)),
          offset(universe::SurfaceOffset(body.id))
    {
        const auto point = At(centre,cellKm);
        eyeKm = SurfaceKm(point)+0.18+3.1*point.habitat.Weight(Biome::Glacier);
    }

    // A glaciated upland is insufficient. Require a submerged main
    // channel and a sight line bounded by exposed walls on both sides.
    bool FjordView(double& lon,double& lat)
    {
        double best=0;
        for (const auto& axis : channels.axes)
        {
            if (!axis.main) continue;
            for (double t : {0.35,0.43,0.49,0.55,0.61})
            {
                const double z=t*axis.length;
                const V pos=axis.Location(z);
                const V n=glm::normalize(pos);
                const auto survey=climate.Sample(n,terrain.SampleLevel(n,1));
                if (survey.env.seaIce>0.18 || survey.env.lakeKm>0) continue;
                const V heading=glm::normalize(axis.Location(z-4.8)-pos);
                const V right=glm::normalize(glm::cross(heading,n));
                auto at=[&](double x,double y,int level) {
                    return At(glm::normalize(pos+right*x+heading*y),cellKm,level);
                };
                const double d=1.65*axis.width;
                const double relief=std::min(at(d,2.,5).ground.heightKm,at(-d,2.,5).ground.heightKm);
                if (relief/d<0.18 || relief>1.45) continue;
                // Former ice is routed from the catchment. The downstream
                // water cell need not have accumulated local snowfall.
                const double score=(0.7+0.3*survey.env.formerIce)*(1-0.46*Cloud(n,false,0.1))*(1-0.46*Cloud(n,true,0.1))
                                  /(1+std::abs(relief/d-0.45)+0.35*std::abs(axis.width-0.96));
                if (score<=std::max(0.15,best)) continue;
                bool open=true;
                for (int j=0;j<=10 && open;++j)
                {
                    const auto sample=at(0.,0.48*j,8);
                    open=sample.ground.heightKm<0 && sample.habitat.env.seaIce<0.25;
                }
                if (!open) continue;
                best=score;
                centre=n;
                east=right;
                north=glm::cross(n,right);
            }
        }
        if (best==0) return false;
        patchKm=0.016;
        eyeKm=0.014;
        lon=glm::degrees(std::atan2(centre.x,centre.z));
        lat=glm::degrees(std::asin(centre.y));
        return true;
    }

    // Survey at a fixed resolution. Refine the best candidates with the same
    // local terrain evaluator as the camera, so zoom does not select a new site.
    bool Locate(std::string_view name, double& lonDeg, double& latDeg)
    {
        if (name=="fjord") return FjordView(lonDeg,latDeg);
        const bool beach = name=="beach", shore = name=="lakeshore";
        if (beach) name="ocean";
        if (shore) name="lake";
        const auto it = std::find(universe::biomeNames.begin(), universe::biomeNames.end(), name);
        if (it == universe::biomeNames.end()) return false;
        const auto target = Biome(it - universe::biomeNames.begin());
        struct Site { double score, lon, lat; V n; };
        std::vector<Site> sites;
        for (int y = -64; y < 64; ++y)
            for (int x = -128; x < 128; ++x)
            {
                const double lat = glm::radians((y + 0.5) * 180 / 128);
                const double lon = glm::radians((x + 0.5) * 180 / 128);
                const V n(std::cos(lat) * std::sin(lon), std::sin(lat), std::cos(lat) * std::cos(lon));
                const auto ground = terrain.SampleLevel(n,1);
                const auto h = climate.Sample(n,ground);
                if (h.Weight(target)<=0) continue;
                const double lakeScore = target==Biome::Lake ?
                    (0.15+0.85*glm::smoothstep(0.,12.,h.env.temperature))
                    *glm::smoothstep(0.,0.15,h.env.lakeKm-ground.heightKm)
                    *(1-Cloud(n,false,1.))*(1-Cloud(n,true,1.)) : 1.;
                double beachScore = 1;
                if (beach)
                {
                    if (ground.heightKm>=0 || h.env.temperature<18) continue;
                    const V heading = glm::cross(n,V(std::cos(lon),0,-std::sin(lon)));
                    const auto bank = terrain.SampleLevel(glm::normalize(n*radius+heading*190.),1);
                    if (bank.heightKm<=0) continue;
                    beachScore = glm::smoothstep(18.,28.,h.env.temperature)*(1-Cloud(n,false,1.))
                               /(1+std::abs(ground.heightKm)+bank.heightKm);
                }
                const double score = beachScore*lakeScore*h.Weight(target) * (target == Biome::Glacier ? (0.1 + h.env.relief)
                    * (0.1 + h.env.moisture) * (1 - glm::smoothstep(0.92, 1.38, std::abs(lat))) : 1.)
                                   * (1 - glm::smoothstep(1.26, 1.56, std::abs(lat)));
                if (score > 0) sites.push_back({score, lon, lat, n});
            }
        std::stable_sort(sites.begin(), sites.end(), [](const Site& a, const Site& b) { return a.score > b.score; });
        for (size_t i = 0; i < std::min(size_t(64), sites.size()); ++i)
        {
            auto site = sites[i];
            auto point = At(site.n, cellKm, 8);
            if (point.habitat.Dominant() != target) continue;
            if (shore || beach)
            {
                // Bracket a dry bank along the default (north) heading.
                // Refine on the same terrain as the landing camera.
                const V heading = glm::cross(site.n,V(std::cos(site.lon),0,-std::sin(site.lon)));
                auto direction = [&](double km){ return glm::normalize(site.n*radius+heading*km); };
                auto submerged = [&](double km) {
                    const auto sample = At(direction(km),cellKm,8);
                    return beach ? sample.ground.heightKm<=0 : sample.habitat.env.lakeKm>0;
                };
                double wet=0, dry=0.5;
                while (dry<512 && submerged(dry)) { wet=dry; dry*=2; }
                if (dry>=512) continue;
                while (dry-wet>0.001)
                {
                    const double mid=0.5*(wet+dry);
                    if (submerged(mid)) wet=mid;
                    else dry=mid;
                }
                const V n=direction(std::max(0.,wet-(beach ? 0.07 : 0.15)));
                point=At(n,cellKm,8);
                if (!Submerged(point) || Submerged(At(direction(dry),cellKm,8))) continue;
                if (beach && (point.habitat.env.lakeKm>0 || point.shore.bank<0.6 || point.ground.heightKm < -0.012)) continue;
                site={site.score,std::atan2(n.x,n.z),std::asin(n.y),n};
            }
            centre = site.n;
            east = V(std::cos(site.lon), 0, -std::sin(site.lon));
            north = glm::cross(centre, east);
            lonDeg = glm::degrees(site.lon);
            latDeg = glm::degrees(site.lat);
            eyeKm = SurfaceKm(point) + 0.18 + 3.1 * point.habitat.Weight(Biome::Glacier);
            if (beach || shore) { eyeKm=SurfaceKm(point)+0.012; patchKm=0.008; }
            return true;
        }
        return false;
    }

    V Direction(double x, double z) const
    {
        return glm::normalize(centre * radius + patchKm * (east * x + north * z));
    }

    Point At(V n, double footprintKm, double lod = -1) const
    {
        auto ground = lod >= 0 ? terrain.SampleAt(n, lod) : terrain.Sample(n);
        double valleyIce = 0, fracture = 0, moraine = 0;
        Desert deposit{};
        auto habitat = climate.Sample(n, ground);
        const double arid = habitat.Weight(Biome::Dunes)+habitat.Weight(Biome::Mesa)+habitat.Weight(Biome::Canyon);
        if (arid+0.5*habitat.Weight(Biome::Barren)>0.01)
            deposit = Desert::Sample(n*radius,offset,ground.heightKm,footprintKm);
        // Progressively admit body-fixed wavelengths as the footprint shrinks.
        // A change in the observer's location never reseeds a feature.
        const double coarse = 1 - glm::smoothstep(4., 14., footprintKm);
        if (coarse > 0)
        {
            const V p = n * radius;
            auto weight = [&](Biome b) { return habitat.Weight(b); };
            const double rugged = std::max(habitat.env.relief, double(ground.uplift));
            const double ridge = universe::Perlin(p / 19. + offset);
            const double valley = 1 - glm::smoothstep(0., 0.42, std::abs(ridge));
            const double gully = std::abs(universe::Perlin(p / 6. + offset));
            const double ice = weight(Biome::Glacier);
            const double fjord = weight(Biome::Fjord);
            const double canyon = weight(Biome::Canyon);
            const double dunes = weight(Biome::Dunes) * (1 - glm::smoothstep(0.12, 0.42, footprintKm));
            double height = (0.14 + 0.67 * rugged) * ridge + 0.36 * gully * rugged;
            height += weight(Biome::Karst) * (glm::smoothstep(0.3, 0.62, gully) - 0.5) * 0.43;
            height += 0.11*arid*glm::smoothstep(0.01,0.06,arid)*deposit.rock;
            height += weight(Biome::Mesa) * 0.23 * glm::smoothstep(-0.1, 0.17, ridge);
            height -= canyon * (0.67 * valley + 0.24 * (1 - glm::smoothstep(0., 0.18, gully)));
            if (dunes*deposit.sand>0)
                height += dunes*glm::smoothstep(0.01,0.06,arid)*deposit.sand*0.065*Desert::Dune(p/1.9+offset,glm::normalize(V(0.73,0.21,-0.58)));
            height += fjord * (0.77 - 1.8 * valley);
            // A concave trough in the glacier catchment. The tongue fills its low
            // points first. Falling ice balance reveals the eroded rock.
            const double scour = habitat.env.formerIce * rugged * valley;
            height -= 0.54 * scour;
            height += ice * (0.13 + 0.38 * scour);
            // Glacially dissected uplands keep ridges between adjacent
            // troughs. Expose the same shorter wavelengths at every zoom.
            const double dissected=habitat.env.formerIce*glm::smoothstep(0.04,0.54,rugged)
                                   *glm::smoothstep(0.,0.45,double(ground.heightKm));
            if (dissected>0 && footprintKm<6)
            {
                // Closely spaced cirques leave narrow divides between them.
                // Keep the ridge field independent of the local camera grid.
                const V warped=p+V(2.8*ridge,1.6*gully,2.1*ridge);
                double divides=0;
                for (double scale : {5.6,2.7,1.25,0.57,0.26})
                {
                    if (scale<=footprintKm) break;
                    const double v=universe::Perlin(warped/scale+offset);
                    const double ridgeHeight=0.36-std::sqrt(v*v+0.005);
                    divides+=ridgeHeight*scale*0.31*glm::smoothstep(1.,2.,scale/footprintKm);
                }
                height+=dissected*(divides+(0.18-0.81*gully)*(1-glm::smoothstep(1.,6.,footprintKm)));
            }
            // Net exchange comes from the catchment survey.
            const double exchange = std::tanh(12*habitat.env.bedChange);
            height += 0.065*exchange*(1-0.72*rugged);
            double detail = 0;
            for (double scale = 3.; scale > 0.09 && scale > footprintKm; scale *= 0.5)
                detail += universe::Perlin(p / scale + offset) * scale * 0.046 * glm::smoothstep(1., 2., scale / footprintKm);
            height += detail * (0.24 + rugged) * (1 - ice * valley);
            // Anchor catchments in the climate grid, never in camera coordinates.
            // Their envelopes vanish before the date line, cell edges and poles.
            if (ice + fjord > 0 && rugged > 0)
            {
                constexpr double pitch = std::numbers::pi / 128;
                const double lon = std::atan2(n.x, n.z) / pitch, lat = std::asin(std::clamp(n.y, -1., 1.)) / pitch;
                const double u = lon - std::floor(lon) - 0.5;
                const double v = lat - std::floor(lat) - 0.5;
                const double envelope = (1 - glm::smoothstep(0.29, 0.49, std::max(std::abs(u), std::abs(v))))
                                      * (1 - glm::smoothstep(0.94, 1., std::abs(n.y)));
                const double cell = radius * pitch;
                const double x = u * cell * std::cos(lat * pitch) / cellKm;
                const double z = 140 + v * cell / cellKm;
                if (z > 0 && z < 1024 && std::abs(x) < 470)
                {
                    const double mask = envelope * glm::smoothstep(0., 120., z)
                                      * (1 - glm::smoothstep(800., 1024., z))
                                      * (1 - glm::smoothstep(290., 470., std::abs(x))) * rugged;
                    const auto section = glacier.At(x, z, ridge * 33);
                    const double mass = section.thickness * ice;
                    const double trough = (section.bed + mass - 52) * 0.029;
                    height = std::lerp(height, trough, mask * (ice + fjord));
                    valleyIce = mask * glm::smoothstep(0., 9., mass) * coarse;
                    fracture = section.crack;
                    moraine = section.moraine;
                }
            }
            const double coast = glm::smoothstep(0.,0.48,std::abs(double(ground.heightKm)));
            const double wetland = glm::smoothstep(0.48,0.91,habitat.env.moisture)
                                 * glm::smoothstep(0.31,0.87,habitat.env.runoff)*(1-rugged);
            const double relief = std::max({coast,fjord,ice,double(ground.uplift),0.32*wetland});
            ground.heightKm += float(coarse * height * (0.055+0.945*relief));
            habitat = climate.Sample(n, ground);
        }
        const auto previousHeight=ground.heightKm;
        const auto wall=channels.Carve(n*radius,footprintKm,ground.heightKm);
        if (previousHeight!=ground.heightKm) habitat=climate.Sample(n,ground);
        Shore shore;
        const auto& env = habitat.env;
        const double relative = ground.heightKm-env.lakeBankKm;
        if (climate.Water()>0.01 && relative<0.025 && relative>-0.58)
        {
            const double suspended = (env.drainage.sediment+env.drainage.flour)/std::max(1e-9,env.drainage.flow);
            shore = Shore::Survey(n*radius,offset,env.temperature,std::max({env.relief,double(ground.uplift),wall.weight}),
                                  suspended,env.lakeBankKm>0);
            ground.heightKm = float(env.lakeBankKm+shore.Profile(relative));
        }
        return {ground, habitat, valleyIce, fracture, moraine, deposit,shore,wall};
    }

    static constexpr double CloudHeight(bool upper) { return upper ? 8.6 : 2.7; }

    double Cloud(V n,bool upper,double footprint) const
    {
        if (climate.Water()<=0) return 0;
        const double lat = std::abs(n.y);
        const double west = glm::smoothstep(0.37,0.72,lat);
        const double angle = 1.13*n.y*n.y+0.043*universe::Perlin(n*7.+offset);
        const V advected(n.x*std::cos(angle)+n.z*std::sin(angle),n.y,n.z*std::cos(angle)-n.x*std::sin(angle));
        const V q = advected*6.+offset+(upper ? 8.7 : 0.);
        const V curl(universe::Perlin(q+3.),universe::Perlin(q*1.7),universe::Perlin(q-11.));
        const V weather = q+curl*(0.125+0.21*west);
        if (upper)
        {
            // High ice filaments follow zonal shear. Compress the coordinate
            // along the wind, relaxing the anisotropy towards the poles.
            const V shear = V(advected.z,0,-advected.x);
            const double warp = universe::Perlin(weather*1.7);
            const V band = V(advected.x,advected.y*4.6,advected.z)*4.+offset
                         +0.19*curl+V(0,0.54*warp,0)+shear*warp;
            const double front = glm::smoothstep(-0.26,0.38,universe::Perlin(weather)+0.18*west);
            double fibres = 0;
            for (double scale=1.,gain=0.62;scale<=32 && footprint*scale<320;scale*=2,gain*=0.68)
                fibres += gain*universe::Perlin(band*scale)*(1-glm::smoothstep(0.2,1.,scale*footprint/320));
            return 0.42*climate.Water()*front*glm::smoothstep(-0.22,0.55,fibres+0.08*warp);
        }
        double density = 0;
        double strength = 0.56;
        for (double scale=1.;scale<=256 && 1250/scale>footprint;scale*=2)
        {
            density += strength*universe::Perlin(weather*scale+q*(0.17*std::sqrt(scale)));
            strength *= 0.74;
        }
        const double convergence = 1-glm::smoothstep(0.08,0.32,lat);
        const double desert = glm::smoothstep(0.21,0.40,lat)*(1-west);
        const double cover = density+0.12*convergence-0.19*desert+0.075*west;
        return climate.Water()*glm::smoothstep(0.035,0.54,cover)*0.97;
    }

    double Shadow(V point,V sun,double footprint) const
    {
        const double mu = glm::dot(point,sun);
        if (mu<=0) return 1;
        double transmission = 1;
        for (bool upper : {false,true})
        {
            const double shell = radius+CloudHeight(upper);
            const double gap = shell*shell-glm::dot(point,point);
            if (gap<=0) continue;
            const V n = (point+sun*(std::sqrt(mu*mu+gap)-mu))/shell;
            transmission *= 1-0.67*Cloud(n,upper,footprint);
        }
        return transmission;
    }

    static double WaterFresnel(double cosine)
    {
        return 0.0204 + 0.9796 * std::pow(1 - cosine, 5);
    }

    static V Ocean(double metres,V normal,V view,V sun,double wind,double sediment,
                   V waterColour = V(0.002,0.014,0.052),V bed = V(0.34,0.5,0.36),double resolved = 0)
    {
        const double mu = std::clamp(glm::dot(normal,view),0.,1.);
        const double light = std::clamp(glm::dot(normal,sun),0.,1.);
        // Two refracted legs through the water column. RGB coefficients
        // approximate clear water with an additional suspended load.
        auto secant = [](double c) { return 1/std::sqrt(1-(1-c*c)/(1.333*1.333)); };
        const double path = std::max(0.,metres)*(secant(mu)+secant(light));
        const V transmission = glm::exp(-path*(V(0.19,0.041,0.022)+sediment*V(0.034,0.052,0.078)));
        const V scatter = glm::mix(waterColour,V(0.034,0.139,0.117),sediment*0.5);
        const V bottom = glm::mix(scatter,bed,transmission);
        const double fresnel = WaterFresnel(mu);
        const double variance = 0.009+0.041*std::clamp(wind,0.,1.);
        const V sum = sun+view;
        const double cosine = std::max(0.,glm::dot(normal,sum)/std::max(1e-9,glm::length(sum)));
        const double slope2 = 1/std::max(1e-8,cosine*cosine)-1;
        // Resolved wave facets supply their own solar reflection. Use the
        // half vector for the unresolved lobe, including at grazing views.
        const double facet = 0.5*glm::length(sum);
        const double specular = (1-resolved)*WaterFresnel(facet)*light*std::exp(-slope2/variance)
                              /(4*variance*std::max(mu,0.09));
        return glm::mix(bottom,V(0.13,0.255,0.44),fresnel*(1-resolved))+V(specular);
    }

    static double PackCover(V position,double fraction,double footprint)
    {
        if (fraction<=0 || fraction>=1 || footprint>=42) return fraction;
        // Resolve leads only where the survey predicts mixed cover. A
        // shrinking footprint exposes smaller fractures in the same field.
        // Large fractures follow zero contours. Smaller, signed breakup
        // terms interrupt them so a whole floe is not outlined uniformly.
        auto band = [&](double scale) {
            if (scale<=2*footprint) return 0.;
            return universe::Perlin(position/scale)*(1-glm::smoothstep(0.15,0.5,footprint/scale));
        };
        const double fault = std::abs(band(84.)+0.36*band(37.));
        const double fragments = band(19.)+0.74*band(7.)+0.52*band(2.)+0.36*band(0.7);
        const double rank = 0.5+0.5*std::tanh(3.6*(fault-0.18+0.65*fragments));
        const double blur = std::min(0.45,0.025+0.048*footprint);
        const double lo = std::max(0.,rank-blur), hi = std::min(1.,rank+blur);
        const double mask = std::clamp((hi-(1-fraction))/(hi-lo),0.,1.);
        // As floes become subpixel, the survey average replaces the
        // binary mask. Keep the transition continuous at the last octave.
        return std::lerp(mask,fraction,glm::smoothstep(0.,1.,std::sqrt(footprint/42.)));
    }

    double SurfaceIce(V n,const universe::Environment& env,double footprint) const
    {
        return env.lakeKm>0 ? 1-glm::smoothstep(-6.,0.,env.temperature)
            : PackCover(n*radius+offset*13.-env.iceDriftKm,std::max(0.,env.seaIce),footprint);
    }

    V Water(V n,const Point& p,V view,V sun,double footprint,double resolved = 0) const
    {
        const V q = n*radius/580.+offset;
        const double wind = 0.5+0.45*universe::Perlin(q);
        const auto& env = p.habitat.env;
        const double depth = std::max(0.,1000.*(env.lakeKm-p.ground.heightKm));
        const auto& river = env.drainage;
        const double fresh = env.lakeKm>0 ? 1. : river.flow/(river.flow+2.);
        const double suspension = (river.sediment+river.flour)/std::max(1e-9,river.flow);
        const double load = std::clamp(0.14*std::exp(-depth/230.)+fresh*suspension,0.,1.);
        const V tint = glm::mix(V(0.002,0.014,0.052),river.Colour(0),fresh);
        // Backtrace the fracture field along the survey current. Velocity
        // differences distort the floes without a planet-wide fixed axis.
        const double ice = SurfaceIce(n,env,footprint);
        const double thickness = env.lakeKm>0 ? ice : env.iceVolume/std::max(1e-6,env.seaIce);
        const V floe = glm::mix(V(0.15,0.26,0.33),V(0.65,0.79,0.88),1-std::exp(-thickness/0.45));
        V bed(0.21,0.22,0.15);
        if (depth<250)
        {
            const V site = n*radius+offset;
            const double patch = universe::Perlin(site/2.7)+0.47*universe::Perlin(site/0.53);
            // Smaller gaps in the grass bed resolve on approach.
            double meadow = patch;
            if (footprint<0.25)
                meadow += (1-glm::smoothstep(0.08,0.25,footprint))*
                    (0.42*universe::Perlin(site/0.13)+0.28*universe::Perlin(site/0.038));
            const double grass = glm::smoothstep(0.5,3.,depth)*(1-glm::smoothstep(10.,28.,depth))
                               *glm::smoothstep(0.03,0.46,meadow);
            bed = glm::mix(bed,p.shore.Sand(0.)*(1+0.23*patch),p.shore.sand);
            bed = glm::mix(bed,V(0.055,0.128,0.058),grass);
        }
        const double turquoise = p.shore.bank*std::exp(-depth/32.)*(1-fresh);
        const V scatter = glm::mix(tint,V(0.014,0.205,0.215),turquoise);
        const double opticalDepth = depth*(1+1.15*turquoise);
        return glm::mix(Ocean(opticalDepth,n,view,sun,wind,load,scatter,bed,resolved),floe*(0.91+0.14*wind),ice);
    }

    // Visible land units range from sedimentary basins to exposed folded
    // strata. Keep all wavelengths fixed to the body across the descent.
    V Regional(V n,const Point& p,double footprint) const
    {
        const auto& h = p.habitat;
        const double km = p.ground.heightKm;
        const V pos = n*radius;
        auto field = [&](double scale,int octaves) {
            double sum = 0, strength = 0.62;
            for (int i=0; i<octaves && scale>footprint; ++i)
            {
                sum += strength*universe::Perlin(pos/scale+offset+double(i)*17.)
                     * glm::smoothstep(1.,2.,scale/footprint);
                strength *= 0.63;
                scale *= 0.49;
            }
            return sum;
        };
        const double province = field(890,6);
        const double fine = field(117,5);
        const double strata = km+0.65*province+0.19*fine;
        const double high = glm::smoothstep(0.55,3.8,km+0.8*fine);
        const double ridge = p.ground.material;
        const double bare = glm::smoothstep(0.06,0.47,h.Weight(Biome::Dunes)+h.Weight(Biome::Mesa)
                                   +h.Weight(Biome::Canyon)+0.5*h.Weight(Biome::Barren));
        V colour = Material(p,0,0);
        if (bare>0)
        {
            // A deep sand sheet buries small changes in the substrate.
            // Where the wind strips it away, rock edges stay sharp.
            const auto [sand,beds,drift] = p.deposit;
            const double scarps = glm::smoothstep(0.12,0.52,strata*0.27+0.56*fine-0.19*ridge);
            const double iron = glm::smoothstep(-0.48,0.54,field(640,4)+0.15*drift);
            const V pavement = glm::mix(V(0.44,0.315,0.218),V(0.18,0.125,0.091),scarps);
            const V erg = glm::mix(V(0.68,0.518,0.305),V(0.547,0.311,0.119),iron);
            V dry = glm::mix(pavement,erg*(1+0.14*drift),sand);
            dry = glm::mix(dry,V(0.148,0.102,0.071),beds*0.72);
            const double alluvium = glm::smoothstep(0.,0.08,h.env.bedChange)*(1-sand);
            dry = glm::mix(dry,V(0.51,0.386,0.263),alluvium);
            colour = glm::mix(colour,dry,bare);
        }
        const double forest = h.Weight(Biome::Forest)+h.Weight(Biome::Karst);
        const double humid = glm::smoothstep(0.46,0.85,h.env.moisture);
        const double canopy = glm::clamp(forest*(0.84+0.26*province+0.15*fine),0.,1.);
        const V foliage = glm::mix(V(0.052,0.104,0.036),V(0.009,0.041,0.015),humid);
        colour = glm::mix(colour,foliage*(0.86+0.36*fine),canopy);
        const double flood = glm::smoothstep(0.34,0.88,h.env.runoff)*humid
                           *(1-glm::smoothstep(0.,0.18,km))*(1-h.env.relief);
        colour = glm::mix(colour,V(0.018,0.055,0.036),flood);
        const double mountain = glm::clamp(high*0.59+p.ground.uplift*0.77,0.,1.)*(1-h.Weight(Biome::Glacier));
        colour = glm::mix(colour,V(0.18,0.156,0.132)*(0.55+0.75*ridge),mountain);
        const double snow = glm::smoothstep(1.8,4.1,km+fine)* (1-glm::smoothstep(-7.,2.,h.env.temperature));
        colour = glm::mix(colour,V(0.82,0.87,0.93),snow*climate.Water());
        colour *= glm::clamp(0.92+0.26*province+(1-0.78*bare)*(0.26*fine+0.15*(ridge-0.5)),0.39,1.44);
        if (km<=0 && climate.Water()>0.01)
            colour = glm::mix(V(0.002,0.012,0.041),V(0.017,0.13,0.154),std::exp(km*5));
        const double bank = p.BankHeight();
        const double beach = p.shore.Cover(bank);
        const double fringe = p.shore.sand*glm::smoothstep(0.002,0.012,bank)*(1-glm::smoothstep(0.012,0.025,bank));
        colour = glm::mix(colour,foliage*(0.92+0.3*fine),fringe*canopy);
        return glm::mix(colour,p.shore.Sand(bank),beach);
    }

    static V Cliff(const Point& p,V normal,double grain,V base)
    {
        return p.ground.heightKm<0 ? base : Cliff(p.wall,normal,grain,base,p.habitat.env.temperature<-3);
    }

    static V Cliff(const IceChannels::Wall& wall,V normal,double grain,V base,bool cold)
    {
        if (wall.weight<=0) return base;
        Fjord cliff;
        cliff.phase=wall.phase;
        const V stone=cliff.Rock(wall.local,normal,grain,cold,
                                 {76,wall.cone,wall.incline});
        return glm::mix(base,stone,wall.weight);
    }

    static V Material(const Point& p, double slope, double grain)
    {
        const auto& h = p.habitat;
        const double bare = glm::smoothstep(0.08, 0.4, slope + 0.08 * grain);
        const double exposed = std::max(bare, h.Weight(Biome::Fjord) * 0.75);
        const V rock = V(0.215, 0.203, 0.19) * (1 + 0.48 * grain);
        V land = glm::mix(h.Colour() * (0.93 + grain * 0.32), rock, exposed);
        const V ice = glm::mix(V(0.45, 0.69, 0.8), V(0.106, 0.09, 0.083), p.moraine);
        const V base = glm::mix(land, ice * (1 - 0.76 * p.fracture), p.valleyIce);
        return glm::mix(base,p.shore.Sand(p.BankHeight()),p.shore.Cover(p.BankHeight()));
    }

    double Height(double x, double z, const Point& p) const
    {
        // Curvature relative to the observer's tangent plane.
        const double drop = (x * x + z * z) * patchKm * patchKm / (2 * radius);
        const double surface = SurfaceKm(p);
        return (surface - eyeKm - drop) / patchKm;
    }
};

} // namespace bhr::preview
