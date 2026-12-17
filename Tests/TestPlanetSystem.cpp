#include "Universe/Climate.h"
#include "Universe/SeaIce.h"
#include "Tools/WorldSurface.h"
#include "Tools/EnvelopeWeather.h"
#include "Tools/RockProvinces.h"
#include "Tools/WaterWaves.h"
#include "Tools/Drainage.h"
#include "Tools/PreviewParallel.h"
#include "Tools/TreeForm.h"
#include "Tools/GroveRaster.h"
#include <map>
#include <numeric>
#include "Tools/Fjord.h"
#include "Tools/EclipseSky.h"
#include "Universe/BodyTerrain.h"
#include "Universe/TerrainNoise.h"
#include "Universe/PlanetSystem.h"

#include <gtest/gtest.h>
#ifdef BHR_TERRAIN_SIMD
#include <hwy/targets.h>
#endif

#include <chrono>
#include <thread>
#include <cmath>
#include <numbers>
#include <set>

using namespace bhr::universe;

namespace {

void CheckOrbit(const Satellite& body, double parentMass)
{
    const Orbit& orbit = body.orbit;
    const double r = orbit.radiusKm;
    const double omega = 2 * std::numbers::pi / orbit.periodSeconds;
    EXPECT_NEAR(omega * omega * r * r * r / (parentMass + body.massKg), 6.67430e-20, 1e-32);
    EXPECT_NEAR(glm::length(orbit.PositionKm(0)), r, r * 1e-12);
    EXPECT_LT(glm::length(orbit.PositionKm(-orbit.periodSeconds / 2) + orbit.PositionKm(0)), r * 1e-12);
}

TEST(WorldSurface, IceCutsRoundOnlyWhereBothTroughsExist)
{
    using bhr::preview::IceChannels;
    EXPECT_DOUBLE_EQ(IceChannels::Join(1,1,1),1);
    EXPECT_DOUBLE_EQ(IceChannels::Join(1,0.6,1),0.6);
    EXPECT_DOUBLE_EQ(IceChannels::Join(1,0.3,0.8),0.3);
    EXPECT_DOUBLE_EQ(IceChannels::Join(1,0.5,0.52),IceChannels::Join(1,0.52,0.5));
    for (double depth : {0.0001,0.05,0.6})
    {
        const double y=1-depth;
        const double joined=IceChannels::Join(1,y,y);
        EXPECT_LT(joined,y);
        EXPECT_GE(joined,y-0.25*std::min(0.18,0.65*depth));
    }
}

TEST(PlanetSystem, AirlessHeatingFollowsFourthRootOfFlux)
{
    Planet p{};
    p.type=PlanetType::Airless;
    const double t=p.SubstellarK();
    EXPECT_GT(t,380.);
    EXPECT_LT(t,383.);
    EXPECT_NE(p.Regime(),SurfaceRegime::Melt);
    p.flux=256;
    EXPECT_NEAR(p.SubstellarK(),4*t,1e-9);
    EXPECT_EQ(p.Regime(),SurfaceRegime::Melt);
}

TEST(PlanetSystem, LavaEmissionRelativeToReflectedDaylight)
{
    Planet p{};
    p.type=PlanetType::Airless;
    p.flux=875;
    const bhr::preview::RockProvinces rock(p);
    // Independent SI Planck radiance and solar solid angle at this orbit.
    auto radiance=[](double t) {
        constexpr double h=6.62607015e-34,c=299792458.,k=1.380649e-23,w=630e-9;
        return 2*h*c*c/(std::pow(w,5)*std::expm1(h*c/(w*k*t)));
    };
    const double distance=149597870700./std::sqrt(p.flux);
    const double incident=radiance(5772)*std::numbers::pi*std::pow(695700000./distance,2);
    const auto glow=rock.Thermal(p.SubstellarK());
    const double expected=0.88*radiance(p.SubstellarK())*std::numbers::pi/incident;
    // The preview rounds hc/k to 0.01 micrometre kelvin.
    EXPECT_NEAR(glow.r,expected,expected*1e-5);
    EXPECT_GT(glow.r,glow.g);
    EXPECT_GT(glow.g,glow.b);
    EXPECT_LT(rock.Thermal(1594).r,glow.r);
    EXPECT_EQ(rock.Thermal(0).r,0.);
}

TEST(PlanetSystem, CoolingLavaFadesBeyondEveningLimb)
{
    using Rock=bhr::preview::RockProvinces;
    using V=Rock::V;
    // Integration of dT/dt = -k T^4 gives a linear increase in 1/T^3.
    EXPECT_NEAR(Rock::Cooling(2000.,7./3.),1000.,1e-9);
    Planet p{};
    p.type=PlanetType::Airless;
    p.flux=875;
    const Rock rock(p);
    const V sun(0,0,1);
    auto at=[&](double x,double z) {
        const V n=glm::normalize(V(x,0,z));
        return rock.MoltenSurface(n,sun,n,-0.6,0,0).emission;
    };
    const auto vent=at(-1,-0.05);
    EXPECT_GT(vent.r,vent.g);
    EXPECT_GT(vent.g,vent.b);
    EXPECT_GT(vent.r,at(-1,-0.25).r);
    EXPECT_EQ(at(-1,-1).r,0.);
    EXPECT_EQ(at(1,-0.05).r,0.);
    p.flux=306;
    const Rock cool(p);
    const V limb(-1,0,0);
    EXPECT_EQ(cool.MoltenSurface(limb,sun,limb,-0.6,0,0).emission.r,0.);
}

TEST(PlanetSystem, RepeatableSurfacesAndBoundedIcyRings)
{
    std::set<SurfaceRegime> regimes;
    int count=0;
    for (uint64_t seed=0;seed<256;++seed)
    {
        Star star{};
        star.id=seed;
        const auto planets=GeneratePlanets(star);
        const auto replay=GeneratePlanets(star);
        ASSERT_EQ(planets.size(),replay.size());
        for (size_t i=0;i<planets.size();++i)
        {
            const auto& p=planets[i];
            regimes.insert(p.Regime());
            EXPECT_EQ(p.Regime(),replay[i].Regime());
            EXPECT_DOUBLE_EQ(p.ringOuter,replay[i].ringOuter);
            if (p.ringOuter==0) continue;
            ++count;
            EXPECT_TRUE(p.Envelope());
            EXPECT_LT(p.flux,0.32);
            const double r=p.body.radiusKm;
            const double rho=p.body.massKg/((4.*std::numbers::pi/3)*r*r*r*1e9);
            EXPECT_GT(p.ringOuter,1.18);
            EXPECT_LT(p.ringOuter,2.44*std::cbrt(rho/930.));
            for (const auto& m : p.moons)
                EXPECT_LT(p.ringOuter*r,m.orbit.radiusKm-m.radiusKm);
            const bhr::preview::EnvelopeWeather weather(p);
            EXPECT_DOUBLE_EQ(weather.OpticalDepth(1.),0.);
            EXPECT_DOUBLE_EQ(weather.OpticalDepth(p.ringOuter),0.);
            EXPECT_DOUBLE_EQ(weather.OpticalDepth(1.18+weather.gap*(p.ringOuter-1.18)),0.);
            EXPECT_GT(weather.OpticalDepth(1.18+0.3*(p.ringOuter-1.18)),0.);
        }
    }
    EXPECT_GT(count,0);
    EXPECT_EQ(regimes.size(),12u);
}

TEST(PlanetSystem, StableHierarchyAndKeplerOrbits)
{
    std::set<uint64_t> ids;
    for (uint64_t seed = 0; seed < 64; ++seed)
    {
        Star star{};
        star.id = seed;
        const auto planets = GeneratePlanets(star);
        const auto replay = GeneratePlanets(star);
        ASSERT_EQ(planets.size(), replay.size());
        ASSERT_FALSE(planets.empty());
        double previous = 695700;
        for (size_t i = 0; i < planets.size(); ++i)
        {
            const auto& p = planets[i];
            EXPECT_TRUE(ids.insert(p.body.id.value).second);
            EXPECT_EQ(p.body.id.value, replay[i].body.id.value);
            EXPECT_EQ(p.body.orbit.radiusKm, replay[i].body.orbit.radiusKm);
            EXPECT_GT(p.body.orbit.radiusKm, previous);
            previous = p.body.orbit.radiusKm;
            CheckOrbit(p.body, 1.98847e30);
            double inner = 4 * p.body.radiusKm;
            for (const auto& m : p.moons)
            {
                EXPECT_TRUE(ids.insert(m.id.value).second);
                EXPECT_GT(m.orbit.radiusKm, inner);
                EXPECT_LT(m.orbit.radiusKm, 0.4 * previous * std::cbrt(p.body.massKg / (3 * 1.98847e30)));
                inner = m.orbit.radiusKm + m.radiusKm;
                CheckOrbit(m, p.body.massKg);
            }
        }
    }
}

} // namespace

TEST(BodyTerrain, FreshReliefAndSuperposition)
{
    const auto simple = CraterShape::Fresh(1);
    EXPECT_NEAR(simple.Apply(1, 0, 0, 1), 0.036, 1e-9);
    EXPECT_NEAR(simple.Apply(0, 0, 0, 1), -0.16, 1e-9);
    const auto large = CraterShape::Fresh(100);
    EXPECT_NEAR(large.depthKm, 4.18, 0.01);
    EXPECT_NEAR(large.rimKm, 1.48, 0.01);
    const double oldRim = large.Apply(1, 0, 0, 1);
    EXPECT_NEAR(simple.Apply(0, oldRim, 0, 1), -0.16, 1e-9);
    EXPECT_GT(simple.Apply(1.5, oldRim, 0, 1), oldRim);
    EXPECT_EQ(simple.Apply(3, oldRim, 0, 1), oldRim);
}

TEST(BodyTerrain, NestedSamplesAndWrap)
{
    const auto planet = ReferencePlanets(Star{}).at(2);
    for (auto type : {Geology::Plates, Geology::Lunar})
    {
        const auto& body = type == Geology::Plates ? planet.body : planet.moons.at(0);
        BodyTerrain coarse(body, type, 0), fine(body, type, 2);
        for (int i : {-54, -12, 0, 7, 51})
        {
            const double a = coarse.Spacing() * i;
            const bhr::DVec3 n(std::sin(a), 0, std::cos(a));
            EXPECT_NEAR(coarse.Sample(n).heightKm, fine.Sample(n).heightKm, 1e-5);
        }
        EXPECT_NEAR(fine.Sample({1e-12, 0, -1}).heightKm, fine.Sample({-1e-12, 0, -1}).heightKm, 1e-5);
    }
}

TEST(PlanetSystem, EclipseDiscOverlap)
{
    EXPECT_EQ(VisibleDisc(1, 2, 1), 0);
    EXPECT_EQ(VisibleDisc(1, 2, 3), 1);
    EXPECT_EQ(VisibleDisc(1, 0.5, 0), 0.75);
    EXPECT_NEAR(VisibleDisc(1, 1, 1), 1. / 3 + std::sqrt(3.) / (2 * std::numbers::pi), 1e-12);
}

TEST(PlanetSystem, EclipseParallaxAcrossShadow)
{
    const bhr::preview::EclipseSky shadow{0.005, 1100., 200000.};
    const bhr::DVec3 sun(0, 0, 1);
    EXPECT_EQ(shadow.Visible({0, 0, 0}, sun), 0);
    EXPECT_EQ(shadow.Visible({0, 0, 150}, sun), 0);
    EXPECT_EQ(shadow.Visible({80, 0, 0}, sun), 0);
    const double partial = shadow.Visible({400, 0, 0}, sun);
    EXPECT_GT(partial, 0);
    EXPECT_LT(partial, 1);
    EXPECT_NEAR(partial, shadow.Visible({0, -400, 0}, sun), 1e-12);
    EXPECT_EQ(shadow.Visible({2200, 0, 0}, sun), 1);
}

TEST(Fjord, BedOrientationVariesIndependentlyOfWall)
{
    bhr::preview::Fjord cliff;
    cliff.Build(77, 1024);
    double minAlignment = 1, maxAlignment = 0;
    for (int z = 150; z < 900; z += 5)
    {
        using V = bhr::DVec3;
        const V p(90, 42, z);
        auto difference = [&](V step) {
            return cliff.Bedding(p + step).coordinate - cliff.Bedding(p - step).coordinate;
        };
        const V gradient(difference(V(0.1, 0, 0)), difference(V(0, 0.1, 0)), difference(V(0, 0, 0.1)));
        const double alignment = std::abs(glm::normalize(gradient).x);
        minAlignment = std::min(minAlignment, alignment);
        maxAlignment = std::max(maxAlignment, alignment);
    }
    // Same vertical test face, both crossing and nearly parallel beds.
    EXPECT_LT(minAlignment, 0.25);
    EXPECT_GT(maxAlignment, 0.85);
}

TEST(Climate, FjordsRequireFormerIceRetreatWaterAndRelief)
{
    const TerrainSample shore{0.01f, 0.8f, 0};
    Environment e{3, 0.8, 0, 0, 1, 0, 0, 1};
    auto fjord = [&](double water) { return Climate::Classify(e, shore, water).Weight(Biome::Fjord); };
    EXPECT_EQ(fjord(1), 0);
    e.formerIce = 1;
    EXPECT_GT(fjord(1), 0);
    EXPECT_EQ(fjord(0), 0);
    e.ice = 1;
    EXPECT_EQ(fjord(1), 0);
    e.ice = 0;
    e.coast = 0;
    EXPECT_EQ(fjord(1), 0);
    e.coast = 1;
    e.relief = 0;
    EXPECT_EQ(Climate::Classify(e, {0,0,0}, 1).Weight(Biome::Fjord), 0);
}

TEST(Climate, OrbitalFluxWaterAndHistory)
{
    Star star{};
    star.id = 77;
    const auto body = ReferencePlanets(star)[2].body;
    BodyTerrain terrain(body, Geology::Plates, 1);
    const Climate present(star, body, terrain);
    const Climate dry(star, body, terrain, {0, 0, 0});
    const Climate future(star, body, terrain, {0, 1, 24});
    const Climate replay(star, body, terrain);
    auto closer = body;
    closer.orbit.radiusKm *= 0.5;
    const Climate hot(star, closer, terrain);
    EXPECT_NEAR(hot.Flux(), 4 * present.Flux(), 1e-10);
    EXPECT_NE(future.TiltDegrees(), present.TiltDegrees());
    bool foundIce = false, foundRetreat = false;
    for (int i = -80; i <= 80; i += 4)
        for (int j = 0; j < 360; j += 4)
        {
            const auto a = glm::radians(double(i)), b = glm::radians(double(j));
            const bhr::DVec3 n(std::cos(a) * std::sin(b), std::sin(a), std::cos(a) * std::cos(b));
            const auto t = terrain.Sample(n);
            const auto h = present.Sample(n,t);
            EXPECT_EQ(h.weights, replay.Sample(n,t).weights);
            EXPECT_NEAR(std::accumulate(h.weights.begin(), h.weights.end(), 0.), 1., 1e-12);
            EXPECT_EQ(dry.Sample(n,t).Weight(Biome::Barren), 1);
            EXPECT_EQ(hot.Sample(n,t).Weight(Biome::Glacier), 0);
            foundIce |= h.Weight(Biome::Glacier) > 0.5;
            foundRetreat |= h.Weight(Biome::Fjord) > 0.1;
        }
    EXPECT_TRUE(foundIce);
    EXPECT_TRUE(foundRetreat);
}

TEST(Climate, DateLineAndContinuousLevelOfDetail)
{
    const auto body = ReferencePlanets(Star{})[2].body;
    BodyTerrain terrain(body, Geology::Plates, 1.5);
    const Climate climate(Star{}, body, terrain);
    const auto n = glm::normalize(bhr::DVec3(1., 0.4, -0.31));
    const auto a = terrain.SampleLevel(n,1), b = terrain.SampleLevel(n,2);
    EXPECT_NEAR(terrain.Sample(n).heightKm, (a.heightKm + b.heightKm) / 2, 1e-6);
    const auto left = climate.Sample({1e-10,0,-1}, a), right = climate.Sample({-1e-10,0,-1}, a);
    for (size_t i = 0; i < left.weights.size(); ++i)
        EXPECT_NEAR(left.weights[i], right.weights[i], 1e-6);
}

TEST(Glacier, CrevassesStayInIceAndVaryAcrossTheValley)
{
    const bhr::preview::Glacier glacier(1.3);
    bool foundOpen = false, foundIntact = false;
    for (int z = 0; z <= 1024; z += 4)
        for (int x = -180; x <= 180; x += 4)
        {
            const auto s = glacier.At(x,z,0);
            ASSERT_GE(s.thickness,0);
            if (s.thickness == 0) ASSERT_EQ(s.crack,0);
            foundOpen |= s.crack > 0.8;
            foundIntact |= s.thickness > 5 && s.crack < 0.01;
        }
    EXPECT_TRUE(foundOpen && foundIntact);
}

TEST(Drainage, LooseBedsAndSettling)
{
    using bhr::preview::Runoff;
    const Runoff source{10,0,2};
    Runoff bedrock, sand, pool;
    bedrock.Receive(source,0.2,0);
    sand.Receive(source,0.2,1);
    EXPECT_EQ(sand.flow,bedrock.flow);
    EXPECT_GT(sand.sediment,bedrock.sediment);
    EXPECT_GT(sand.Colour(0).r,bedrock.Colour(0).r);
    pool.Receive(sand,0,1);
    EXPECT_LT(pool.sediment,sand.sediment);
    EXPECT_LT(pool.flour,sand.flour);
    EXPECT_GT(source.Colour(0).b,Runoff{}.Colour(0).b);
    EXPECT_NE(Runoff{}.Colour(0),Runoff{}.Colour(1));
}

TEST(Drainage, ConfluencePreservesDischarge)
{
    std::vector<double> bed(25,3);
    bed[12] = 0;
    std::vector<bhr::preview::Runoff> flow(25);
    flow[11].flow = 2;
    flow[13].flow = 5;
    bhr::preview::Route(bed,5,flow,std::vector<float>(25,1),false);
    EXPECT_EQ(flow[12].flow,7);
    EXPECT_EQ(bed[12],0);
}

TEST(Vegetation, RasterBandsKeepOrderAndClipLastRow)
{
    bhr::preview::GroveRaster::Bands<int,16> bands;
    bands.Reset(35);
    bands.Add(0,34,1);
    bands.Add(16,31,2);
    bands.Add(32,34,3);
    bands.Add(0,-1,4);
    std::array<int,35> pixels{};
    bands.Render(35,[&](int item,auto rows) {
        for (int j=rows.begin;j<rows.end;++j)
            pixels.at(j)=10*pixels.at(j)+item;
    });
    for (int j=0;j<35;++j)
        EXPECT_EQ(pixels[j],j<16 ? 1 : j<32 ? 12 : 13);
    bands.Reset(35);
    for (const auto& bin : bands.bins) EXPECT_TRUE(bin.empty());
}

TEST(Vegetation, MovingAcrossDateLineAndPoleKeepsOverlappingCells)
{
    using V = glm::dvec3;
    using Cover = bhr::preview::Vegetation;
    for (const V n : {V(0,0,-1),V(0,1,0)})
    {
        std::map<uint64_t,V> cells;
        Cover::Cells(n,6400,0.09,77,[&](uint64_t id,V dir) {
            EXPECT_TRUE(cells.emplace(id,dir).second);
        });
        ASSERT_FALSE(cells.empty());
        const V next = glm::normalize(n+V(0.000002,0,0));
        size_t matches = 0;
        Cover::Cells(next,6400,0.06,77,[&](uint64_t id,V dir) {
            ASSERT_TRUE(cells.contains(id));
            EXPECT_LT(glm::length(cells.at(id)-dir),1e-12);
            ++matches;
        });
        EXPECT_GT(matches,0u);
    }
}

TEST(Vegetation, SurveyAndTreeGeometryIndependentOfViewLod)
{
    using Cover = bhr::preview::Vegetation;
    Star star{};
    star.id=77;
    const auto body = ReferencePlanets(star)[2].body;
    bhr::preview::WorldSurface a(star,body,1.,{},{},0,0), b(star,body,8.,{},{},0,0);
    double lon=0, lat=0;
    ASSERT_TRUE(a.Locate("forest",lon,lat));
    ASSERT_TRUE(b.Locate("forest",lon,lat));
    EXPECT_LT(glm::length(a.centre-b.centre),1e-12);
    int trees = 0;
    Cover::Cells(a.centre,a.radius,0.1,body.id.value,[&](uint64_t id,glm::dvec3 n){
        const auto x = Cover::Grow(a,id,n), y = Cover::Grow(b,id,n);
        ASSERT_EQ(bool(x),bool(y));
        if (!x) return;
        ++trees;
        EXPECT_EQ(x->species,y->species);
        EXPECT_EQ(x->heightKm,y->heightKm);
        EXPECT_NEAR(x->baseKm,y->baseKm,1e-9);
    });
    EXPECT_GT(trees,0);
}

TEST(WorldSurface, OceanAttenuationAndSpecularDirection)
{
    using V = glm::dvec3;
    using Surface = bhr::preview::WorldSurface;
    const V n(0,1,0), sun(0.8,0.6,0);
    const auto shallow = Surface::Ocean(3,n,n,sun,0.3,0);
    const auto deep = Surface::Ocean(4000,n,n,sun,0.3,0);
    EXPECT_GT(shallow.g,deep.g);
    EXPECT_GT(deep.b,deep.r);
    const auto glint = Surface::Ocean(4000,n,glm::reflect(-sun,n),sun,0.3,0);
    const auto away = Surface::Ocean(4000,n,sun,sun,0.3,0);
    EXPECT_GT(glint.r,away.r);
    // A fully resolved surface must not also receive the averaged glint.
    const auto resolved = Surface::Ocean(4000,n,glm::reflect(-sun,n),sun,0.3,0, V(0.002,0.014,0.052),V(0),1.);
    EXPECT_NEAR(resolved.r,0.002,1e-10);
    EXPECT_GT(away.b,deep.b);
}

TEST(Climate, SeaIceAndForestRespondToTemperature)
{
    Environment e{-20,0.86,0,0,0,1,0,0};
    const TerrainSample sea{-1,0,0}, land{0.2f,0,0};
    EXPECT_EQ(Climate::Classify(e,sea,1).Dominant(),Biome::SeaIce);
    EXPECT_EQ(Climate::Classify(e,land,1).Weight(Biome::Forest),0);
    e.temperature=26;
    EXPECT_EQ(Climate::Classify(e,sea,1).Dominant(),Biome::Ocean);
    EXPECT_EQ(Climate::Classify(e,land,1).Dominant(),Biome::Forest);
    EXPECT_EQ(Climate::Classify(e,sea,0).Dominant(),Biome::Barren);
}

TEST(Climate, SeasonalPackAndStablePerennialCover)
{
    Star star{};
    star.id = 77;
    const auto body = ReferencePlanets(star)[2].body;
    BodyTerrain terrain(body,Geology::Plates,1);
    const Climate spring(star,body,terrain), autumn(star,body,terrain,{0,1,0,6});
    double north = 0, south = 0;
    bool variation = false;
    for (int y=-88;y<=88;y+=2)
    {
        double lo=1, hi=0;
        for (int x=0;x<360;x+=3)
        {
            const auto a=glm::radians(double(y)), b=glm::radians(double(x));
            const bhr::DVec3 n(std::cos(a)*std::sin(b),std::sin(a),std::cos(a)*std::cos(b));
            const auto t=terrain.Sample(n);
            const auto p=spring.Sample(n,t), q=autumn.Sample(n,t);
            EXPECT_NEAR(p.Weight(Biome::Forest),q.Weight(Biome::Forest),1e-12);
            EXPECT_GE(p.env.seaIce,0);
            EXPECT_LE(p.env.seaIce,1);
            EXPECT_GE(p.env.iceVolume,0);
            EXPECT_TRUE(std::isfinite(glm::length(p.env.iceDriftKm)));
            if (t.heightKm>=-0.25) continue;
            lo=std::min(lo,p.env.seaIce);
            hi=std::max(hi,p.env.seaIce);
            if (std::abs(y)<20) EXPECT_EQ(p.Weight(Biome::SeaIce),0);
            if (y>0) north+=p.env.seaIce-q.env.seaIce;
            else south+=p.env.seaIce-q.env.seaIce;
        }
        variation |= hi-lo>0.1;
    }
    EXPECT_TRUE(variation);
    EXPECT_GT(north,0);
    EXPECT_LT(south,0);
}

TEST(WorldSurface, UnresolvedPackUsesSurveyAndPreservesEndpoints)
{
    using bhr::preview::WorldSurface;
    const glm::dvec3 p(1,2,3);
    EXPECT_EQ(WorldSurface::PackCover(p,0,0.1),0);
    EXPECT_EQ(WorldSurface::PackCover(p,1,0.1),1);
    EXPECT_EQ(WorldSurface::PackCover(p,0.35,80),0.35);
    for (double footprint : {0.01,0.7,5.,41.99,42.})
    {
        double previous = 0;
        for (int i=0; i<=100; ++i)
        {
            const double mask = WorldSurface::PackCover(p,i/100.,footprint);
            EXPECT_GE(mask,previous);
            EXPECT_LE(mask,1);
            previous = mask;
        }
    }
}

TEST(PlanetSystem, SeedBitConversionPreservesStreams)
{
    EXPECT_EQ(detail::IdMix(0),0xe220a8397b1dcdafULL);
    EXPECT_EQ(detail::IdMix(1),0x910a2dec89025cc1ULL);
    EXPECT_EQ(detail::UnitFromBits(0),0.);
    EXPECT_EQ(detail::UnitFromBits(UINT64_MAX),1.-0x1.0p-53);
    EXPECT_EQ(detail::UnitFromKey(0),detail::UnitFromBits(0xe220a8397b1dcdafULL));
}

TEST(PlanetSystem, PoolSurvivesTileFailure)
{
    EXPECT_THROW(bhr::preview::PreviewFor(128,[](int i) {
        if (i==23) throw std::runtime_error("tile error");
    }),std::runtime_error);
    std::array<int,128> values{};
    bhr::preview::PreviewFor(128,[&](int i) { values[i] = i; });
    for (int i=0;i<128;++i) EXPECT_EQ(values[i],i);
}

TEST(BodyTerrain, StreamingPublishesBetweenFramesAndBoundsWork)
{
    const auto body = ReferencePlanets(Star{}).at(2).body;
    BodyTerrain exact(body,Geology::Plates,8), flight(body,Geology::Plates,8);
    using bhr::DVec3;
    const DVec3 focus(0,0,-1);
    EXPECT_THROW(flight.AdvanceStreaming(),std::logic_error);
    EXPECT_THROW(flight.StartStreaming(63,focus),std::invalid_argument);
    flight.StartStreaming(64,focus);
    EXPECT_THROW(flight.StartStreaming(64,focus),std::logic_error);
    auto checkLanding = [&] {
        for (double x : {-0.0001,0.0001})
        {
            const auto n = glm::normalize(DVec3(x,0,-1));
            EXPECT_EQ(flight.Sample(n).heightKm,exact.Sample(n).heightKm);
        }
    };
    checkLanding();
    const double lon = -85.5*std::numbers::pi/256;
    const double lat = 23.5078125*std::numbers::pi/256;
    const DVec3 remote(std::sin(lon)*std::cos(lat),std::sin(lat),std::cos(lon)*std::cos(lat));
    const auto coarse = exact.SampleLevel(remote,1);
    const auto fine = exact.Sample(remote);
    ASSERT_NE(coarse.heightKm,fine.heightKm);
    std::array<float,256> heights{};
    bhr::preview::PreviewFor(256,[&](int i){ heights[i] = flight.Sample(remote).heightKm; });
    for (float h : heights) EXPECT_EQ(h,coarse.heightKm);
    EXPECT_EQ(flight.PendingTiles(),1u);
    const auto deadline = std::chrono::steady_clock::now()+std::chrono::seconds(10);
    // Publish just the level 2 tile, then let the blend mature without
    // requesting finer descendants. The first published frame stays coarse.
    while (flight.PendingTiles() && std::chrono::steady_clock::now()<deadline)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        flight.AdvanceStreaming();
    }
    ASSERT_EQ(flight.PendingTiles(),0u);
    const auto next = exact.SampleLevel(remote,2);
    ASSERT_NE(next.heightKm,coarse.heightKm);
    for (int i=0; i<=4; ++i)
    {
        if (i) flight.AdvanceStreaming();
        const float t = i/4.f;
        EXPECT_FLOAT_EQ(flight.SampleLevel(remote,2).heightKm,
                        std::lerp(coarse.heightKm,next.heightKm,t*t*(3-2*t)));
    }
    while (flight.Sample(remote).heightKm!=fine.heightKm && std::chrono::steady_clock::now()<deadline)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        flight.AdvanceStreaming();
    }
    EXPECT_EQ(flight.Sample(remote).heightKm,fine.heightKm);
    EXPECT_EQ(flight.SampleAt(remote,7.35).uplift,exact.SampleAt(remote,7.35).uplift);
    // The next tile has never been requested. The shared edge must
    // converge to its parent even when the fine samples differ.
    auto edge = [&](double offset) {
        const double angle = lon+std::numbers::pi/512+offset;
        return DVec3(std::sin(angle)*std::cos(lat),std::sin(lat),std::cos(angle)*std::cos(lat));
    };
    ASSERT_NE(exact.Sample(edge(0)).heightKm,exact.SampleLevel(edge(0),7).heightKm);
    EXPECT_NEAR(flight.Sample(edge(-1e-12)).heightKm,flight.Sample(edge(1e-12)).heightKm,1e-5);
    for (int frame=0; frame<12; ++frame)
    {
        bhr::preview::PreviewFor(512,[&](int i){
            const double theta = i*0.17;
            flight.Sample(glm::normalize(DVec3(std::cos(theta), (i%13-6)*0.2, std::sin(theta))));
        });
        EXPECT_LE(flight.ResidentTiles()+flight.PendingTiles(),64u);
        EXPECT_LE(flight.PendingTiles(),32u);
        flight.AdvanceStreaming();
        checkLanding();
    }
}

TEST(BodyTerrain, ContinentalOctavesMatchScalarCache)
{
    RecordProperty("terrain_target",detail::TerrainTarget());
    auto compare = [](bhr::DVec3 p){
        const auto expected = detail::EvaluateFields(p,[](auto v,int count){ return SurfaceNoise(v,count); });
        const auto actual = detail::ContinentalNoise(p);
        ASSERT_EQ(actual.warp,expected.warp);
        ASSERT_EQ(actual.indent,expected.indent);
        ASSERT_EQ(actual.ridge,expected.ridge);
        ASSERT_EQ(actual.folds,expected.folds);
        ASSERT_EQ(actual.broken,expected.broken);
        ASSERT_EQ(actual.relief,expected.relief);
    };
    auto checkTarget = [&] {
        for (double t : {-289.,-1.,-0.5,0.,1./6,0.5,1.,289.})
        {
            compare({t,t,t});
            compare({t,-t,0});
        }
        for (int i=0; i<4096 && !HasFatalFailure(); ++i)
        {
            const auto seed = detail::IdMix(i);
            const auto offset = SurfaceOffset(ObjectId{seed});
            compare(offset+3.2*glm::normalize(bhr::DVec3(std::cos(i),std::sin(i),std::sin(i*0.37))));
        }
    };
#ifdef BHR_TERRAIN_SIMD
    struct RestoreTargets
    {
        ~RestoreTargets() { hwy::SetSupportedTargetsForTest(0); }
    } restore;
    const auto targets = hwy::SupportedAndGeneratedTargets();
    ASSERT_FALSE(targets.empty());
    for (auto target : targets)
    {
        hwy::SetSupportedTargetsForTest(target);
        SCOPED_TRACE(hwy::TargetName(target));
        ASSERT_STREQ(detail::TerrainTarget(),hwy::TargetName(target));
        ASSERT_NO_FATAL_FAILURE(checkTarget());
    }
#else
    ASSERT_STREQ(detail::TerrainTarget(),"GLM");
    checkTarget();
#endif
}

TEST(WorldSurface, CachedPerlinMatchesGlmAcrossLatticeSeams)
{
    for (int i=-578; i<=578; ++i)
    {
        for (double offset : {-1e-9,0.,1e-9,0.31,0.875})
        {
            const glm::dvec3 p(i+offset,-37.7*i+offset,289.*i-offset);
            ASSERT_DOUBLE_EQ(Perlin(p),glm::perlin(p));
        }
    }
    for (int i=0; i<4096; ++i)
    {
        const glm::dvec3 p(88134*std::sin(i),-9.21*i,0.017*i);
        ASSERT_DOUBLE_EQ(Perlin(p),glm::perlin(p));
    }
}

TEST(Climate, SeaIceConservesLatentHeatAndVolumeDuringBreakup)
{
    using detail::SeaIce;
    SeaIce pack;
    constexpr double depth = 10;
    double temperature = SeaIce::freezing-1;
    auto energy = [&]{ return depth*SeaIce::waterHeat*temperature-SeaIce::latent*pack.volume; };
    const double initial = energy();
    pack.Equilibrate(temperature,depth);
    EXPECT_DOUBLE_EQ(temperature,SeaIce::freezing);
    EXPECT_DOUBLE_EQ(initial,energy());
    EXPECT_GT(pack.cover,0);
    EXPECT_LT(pack.cover,1);
    const auto old = pack;
    pack.OpenLeads(0.4);
    EXPECT_LT(pack.cover,old.cover);
    EXPECT_EQ(pack.volume,old.volume);
    EXPECT_GT(pack.Thickness(),old.Thickness());
    temperature+=2;
    const double warm = energy();
    pack.Equilibrate(temperature,depth);
    EXPECT_EQ(pack.cover,0);
    EXPECT_EQ(pack.volume,0);
    EXPECT_DOUBLE_EQ(temperature,SeaIce::freezing+1);
    EXPECT_NEAR(warm,energy(),1e-7);
}

TEST(Vegetation, CrownClustersEncloseTheirDescendants)
{
    using Form = bhr::preview::TreeForm;
    for (auto type : {Form::Species::Spruce,Form::Species::Acacia,Form::Species::Broadleaf})
        for (unsigned seed=0;seed<16;++seed)
        {
            const auto form = Form::Grow(type,seed);
            ASSERT_EQ(form.boughs.size(),form.clusters.size());
            ASSERT_EQ(form.sprays.size()*Form::leavesPerShoot,form.leaves.size());
            size_t first=0;
            for (size_t i=0;i<form.clusters.size();++i)
            {
                const auto [begin,end,bound] = form.clusters[i];
                ASSERT_EQ(first,begin);
                ASSERT_LT(begin,end);
                ASSERT_LE(end,form.sprays.size());
                for (size_t k=begin*Form::leavesPerShoot;k<end*Form::leavesPerShoot;++k)
                    ASSERT_LE(glm::length(form.leaves[k].centre-form.boughs[i].centre)+form.leaves[k].radius,bound);
                first=end;
            }
            EXPECT_EQ(first,form.sprays.size());
        }
}

TEST(WorldSurface, SandBurialAndUnresolvedBeds)
{
    using bhr::preview::Desert;
    const glm::dvec3 seed(93,18,7);
    bool exposed=false, buried=false;
    for (int i=0;i<2048;++i)
    {
        const auto pos=glm::normalize(glm::dvec3(std::cos(i),std::sin(i),std::sin(i*0.7)))*6400.;
        const auto local=Desert::Sample(pos,seed,0.5,0.1);
        const auto distant=Desert::Sample(pos,seed,0.5,32.);
        EXPECT_EQ(local.sand,distant.sand);
        EXPECT_EQ(distant.rock,0.);
        EXPECT_LE(local.rock,1-local.sand);
        exposed |= local.rock>0.2;
        buried |= local.sand==1;
    }
    EXPECT_TRUE(exposed);
    EXPECT_TRUE(buried);
}

TEST(WorldSurface, CloudShadowsUseBothDecksAndRespectAltitude)
{
    using Surface=bhr::preview::WorldSurface;
    Star star{};
    star.id=77;
    const auto planet=ReferencePlanets(star).at(2);
    Surface world(star,planet.body,1.,{},{},0,0);
    bool low=false,high=false;
    for (int i=0;i<256;++i)
    {
        const auto n=glm::normalize(glm::dvec3(std::cos(i),std::sin(i),std::cos(0.51*i)));
        const double a=world.Cloud(n,false,1.), b=world.Cloud(n,true,1.);
        low |= a>0.1;
        high |= b>0.1;
        EXPECT_NEAR(world.Shadow(n*world.radius,n,1.),(1-0.67*a)*(1-0.67*b),1e-9);
        EXPECT_NEAR(world.Shadow(n*(world.radius+5),n,1.),1-0.67*b,1e-9);
        EXPECT_EQ(world.Shadow(n*(world.radius+10),n,1.),1);
    }
    EXPECT_TRUE(low);
    EXPECT_TRUE(high);
}

TEST(Drainage, FloodFindsLowestSaddleAndBalancesLakeAcrossSeam)
{
    // The two ends of the middle row touch across longitude. The wet
    // cells share a spillway at height 3, with another sill at height 5.
    const std::array<double,21> bed{
        8,8,8,8,8,8,8,
        1,3,0,8,0,5,2,
        8,8,8,8,8,8,8};
    for (double demand : {1.,9.})
    {
        Watershed network(bed,7);
        auto& r = network.reaches;
        ASSERT_EQ(r[7].spill,3);
        ASSERT_EQ(r[13].spill,3);
        ASSERT_EQ(r[7].basin,r[13].basin);
        ASSERT_GE(r[7].basin,0);
        r[7].water={4,2,0};
        r[13].water={6,1,1};
        std::vector<bool> processed(r.size());
        for (int i : network.upstreamFirst)
        {
            if (r[i].receiver!=i) ASSERT_FALSE(processed[r[i].receiver]);
            network.Transfer(i,demand,0.5,10);
            processed[i]=true;
        }
        double evaporated=0, deposited=0;
        for (const auto& cell : r)
        {
            evaporated+=cell.evaporated;
            deposited+=cell.bedChange;
        }
        EXPECT_EQ(r[9].water.flow,std::max(0.,10-2*demand));
        EXPECT_EQ(r[11].water.flow,0);
        EXPECT_DOUBLE_EQ(evaporated+r[9].water.flow,10);
        EXPECT_NEAR(deposited+r[9].water.sediment+r[9].water.flour,4,1e-12);
    }
}

TEST(Drainage, FlatInteriorHasOneTerminalSinkWithoutAnOcean)
{
    std::array<double,24> bed;
    bed.fill(2.);
    bed[5]=1.;
    Watershed network(bed,6);
    for (int i : network.upstreamFirst)
    {
        network.reaches[i].water.flow+=1;
        network.Transfer(i,0,0,1);
    }
    EXPECT_EQ(network.reaches[5].water.flow,24);
    EXPECT_THROW(Watershed(bed,5),std::invalid_argument);
}

TEST(WorldSurface, LakeSurfaceAndVegetationShareTheSurvey)
{
    Star star{};
    star.id=77;
    const auto body=ReferencePlanets(star)[2].body;
    bhr::preview::WorldSurface wet(star,body,1.,{},{},0.,0.);
    double lon=0,lat=0;
    ASSERT_TRUE(wet.Locate("lake",lon,lat));
    const auto centre=wet.At(wet.centre,0.08,8);
    ASSERT_TRUE(wet.Submerged(centre));
    EXPECT_GT(wet.SurfaceKm(centre),centre.ground.heightKm);
    EXPECT_GT(centre.habitat.env.drainage.flow,0);
    EXPECT_FALSE(bhr::preview::Vegetation::Grow(wet,1,wet.centre));
    ASSERT_TRUE(wet.Locate("lakeshore",lon,lat));
    const auto nearBank = wet.At(wet.centre,0.08,8);
    EXPECT_TRUE(wet.Submerged(nearBank));
    const auto bank = glm::normalize(wet.centre*wet.radius+wet.north*0.152);
    EXPECT_FALSE(wet.Submerged(wet.At(bank,0.08,8)));
    const Climate dry(star,body,wet.terrain,{0,0,0});
    const auto h=dry.Sample(wet.centre,centre.ground);
    EXPECT_EQ(h.Weight(Biome::Lake),0);
    EXPECT_EQ(h.env.drainage.flow,0);
}

TEST(WorldSurface, ShorePreservesWaterlineAndDeepBed)
{
    using bhr::preview::Shore;
    const Shore tropical{1,1,1}, rock{};
    EXPECT_DOUBLE_EQ(tropical.Profile(0),0);
    EXPECT_DOUBLE_EQ(tropical.Profile(-0.6),-0.6);
    EXPECT_DOUBLE_EQ(tropical.Profile(0.03),0.03);
    EXPECT_GT(tropical.Profile(-0.05),-0.05);
    double previous=-1;
    for (int i=-6000;i<=300;++i)
    {
        const double h=i*0.0001;
        EXPECT_DOUBLE_EQ(rock.Profile(h),h);
        EXPECT_GT(tropical.Profile(h),previous);
        previous=tropical.Profile(h);
    }
    EXPECT_GT(tropical.Sand(0.003).x,tropical.Sand(0).x);
    EXPECT_EQ(Shore::Survey({}, {}, 30.,0.,0.,true).carbonate,0.);
}

TEST(WorldSurface, TropicalBeachAndExtendingRift)
{
    Star star{};
    star.id=77;
    const auto body=ReferencePlanets(star)[2].body;
    bhr::preview::WorldSurface wet(star,body,1.,{},{},0.,0.);
    double lon=0,lat=0;
    ASSERT_TRUE(wet.Locate("beach",lon,lat));
    const auto beach=wet.At(wet.centre,0.08,8);
    EXPECT_TRUE(wet.Submerged(beach));
    EXPECT_EQ(beach.habitat.env.lakeKm,0.);
    EXPECT_GT(beach.shore.carbonate,0.);
    const auto land=glm::normalize(wet.centre*wet.radius+wet.north*0.15);
    EXPECT_FALSE(wet.Submerged(wet.At(land,0.08,8)));

    // Cross the former sill along the rift axis at the shelf-0 camera.
    for (int i=0;i<=10;++i)
    {
        const double a=glm::radians(-29.52+0.052*i), b=glm::radians(-164.04+0.048*i);
        const glm::dvec3 n(std::cos(a)*std::sin(b),std::sin(a),std::cos(a)*std::cos(b));
        for (int level : {5,6,7,8})
            EXPECT_LT(wet.terrain.SampleAt(n,level).heightKm,0.);
    }
}

TEST(WorldSurface, WaterWaveNormalsMatchDisplacementAndFilterByFootprint)
{
    using V = glm::dvec3;
    const V up(0,1,0), p(12.,0.,25.);
    for (bool fresh : {true,false})
    {
        const bhr::preview::WaterWaves waves(V(1,2,3),fresh);
        EXPECT_EQ(waves.Evaluate(p,up,0.,0.).height,0.);
        EXPECT_EQ(waves.Evaluate(p,up,100.,20.).height,0.);
        for (double cell : {0.,0.04,0.5})
        {
            const auto s = waves.Evaluate(p,up,10.,cell);
            EXPECT_NEAR(glm::dot(s.slope,up),0.,1e-12);
            for (const V axis : {V(1,0,0),V(0,0,1)})
            {
                // Centred difference, truncation proportional to (k*h)^2.
                constexpr double h = 1e-6;
                const double a = waves.Evaluate(p+axis*h,up,10.,cell).height;
                const double b = waves.Evaluate(p-axis*h,up,10.,cell).height;
                EXPECT_NEAR(glm::dot(s.slope,axis),(a-b)/(2*h),1e-7);
            }
        }
        for (int x=0;x<100;++x)
            EXPECT_LT(std::abs(waves.Evaluate(V(x,0,0),up,0.12,0.).height),0.12);
    }
}

TEST(PlanetSystem, PopulationHasNoReservedTemperateSlot)
{
    std::set<PlanetType> types;
    bool moonless=false, multiple=false;
    for (uint64_t seed=1;seed<=256;++seed)
    {
        Star star{};
        star.id=seed;
        const auto system=GeneratePlanets(star);
        const auto replay=GeneratePlanets(star);
        for (size_t i=0;i<system.size();++i)
        {
            const auto& p=system[i];
            types.insert(p.type);
            moonless |= p.moons.empty();
            multiple |= p.moons.size()>1;
            EXPECT_EQ(p.type,replay[i].type);
            EXPECT_GE(p.formationKm,p.body.orbit.radiusKm);
            const double au=p.body.orbit.radiusKm*1000/kMetersPerAu;
            EXPECT_NEAR(p.flux*au*au,star.luminositySolar,1e-12);
            if (p.Envelope()) EXPECT_GT(p.body.radiusKm,10000);
        }
    }
    EXPECT_EQ(types.size(),8u);
    EXPECT_TRUE(moonless);
    EXPECT_TRUE(multiple);
}

TEST(WorldSurface, GlacialOutletsAndBranchesPersistAcrossViews)
{
    using Surface=bhr::preview::WorldSurface;
    Star star{};
    star.id=27;
    const auto body=ReferencePlanets(star)[2].body;
    Surface world(star,body,1.,{},{},0.,0.);
    ASSERT_FALSE(world.climate.IceOutlets().empty());
    ASSERT_FALSE(world.channels.axes.empty());
    const bhr::preview::IceChannels::Axis* main=nullptr;
    size_t branches=0;
    for (const auto& axis : world.channels.axes)
    {
        if (axis.main) { main=&axis; continue; }
        ASSERT_NE(main,nullptr);
        const auto junction=axis.Location(0.);
        const double z=glm::dot(junction-main->start,main->along);
        EXPECT_NEAR(glm::length(junction-main->Location(z)),0.,1e-8);
        ++branches;
    }
    EXPECT_GT(branches,0u);
    double lon=0,lat=0;
    ASSERT_TRUE(world.Locate("fjord",lon,lat));
    for (int j=0;j<=8;++j)
    {
        const auto n=glm::normalize(world.centre*world.radius+world.north*(j*0.5));
        EXPECT_TRUE(world.Submerged(world.At(n,0.08,8)));
    }
    float bed=0.42f;
    world.channels.Carve(world.centre*world.radius,20.,bed);
    EXPECT_FLOAT_EQ(bed,0.42f);
    Surface dry(star,body,1.,{},{0,0,0},0.,0.);
    EXPECT_TRUE(dry.channels.axes.empty());
    EXPECT_FALSE(dry.Locate("fjord",lon,lat));
}
