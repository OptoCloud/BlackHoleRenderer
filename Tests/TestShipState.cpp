// App/State/Ship.h: flight mode, the flight step that keeps the camera and the tiered nav
// together, the restart after a preset, and the jump to a generated star.

#include <limits>
#include "App/FlightModel.h"
#include "App/OrbitalMaps.h"
#include <thread>
#include <cstring>
#include "App/State/Scene.h"
#include "App/State/Ship.h"
#include "App/State/LocalFlight.h"
#include "Universe/NearStars.h"
#include "ShipOrbitReference.h"
#include "UI/CabinMesh.h"
#include "UI/CabinPose.h"

#include <gtest/gtest.h>

#include <cmath>
#include <string>

using namespace bhr;

TEST(ShipState, FlightModeSwitchesToFreeFlyOnce)
{
    FlightModel flight;
    Camera camera;
    camera.SwitchToOrbit();
    EXPECT_TRUE(SetFlightMode(flight, camera, true));
    EXPECT_TRUE(flight.on);
    EXPECT_EQ(camera.GetMode(), CameraMode::FreeFly);
    EXPECT_FALSE(SetFlightMode(flight, camera, true));    // already on
    EXPECT_TRUE(SetFlightMode(flight, camera, false));
    EXPECT_FALSE(flight.on);
}

TEST(ShipState, StartFlightModeHonoursTheSavedStateAndDefaultsToOn)
{
    {
        FlightModel flight;                       // no flight.on in the file
        Camera camera;
        camera.SwitchToOrbit();
        EXPECT_TRUE(StartFlightMode(flight, camera, std::nullopt));
        EXPECT_TRUE(flight.on);
        EXPECT_EQ(camera.GetMode(), CameraMode::FreeFly);
    }
    {
        FlightModel flight;                       // saved off: stays off, camera untouched
        Camera camera;
        camera.SwitchToOrbit();
        EXPECT_FALSE(StartFlightMode(flight, camera, false));
        EXPECT_FALSE(flight.on);
        EXPECT_EQ(camera.GetMode(), CameraMode::Orbit);
    }
    {
        FlightModel flight;
        flight.on = true;                         // the row loaded it, nothing else happened
        Camera camera;
        camera.SwitchToOrbit();
        EXPECT_TRUE(StartFlightMode(flight, camera, true));
        EXPECT_TRUE(flight.on);
        EXPECT_EQ(camera.GetMode(), CameraMode::FreeFly);   // the switch really ran
    }
}

TEST(ShipState, StepKeepsTheCameraOnTheNav)
{
    Scene s;
    BlackHoleParams& body = s.HomeHole();
    body.center = DVec3(2.0, 1.0, 0.0);                    // not at the origin
    s.camera.SetLook(body.center + DVec3(0.0, -60.0, 3.0), 1.5707963267948966, 0.0, 0.0);
    FlightModel flight;
    SetFlightMode(flight, s.camera, true);
    bool keys[16] = {};
    keys[CameraKey_Forward] = true;
    for (int i = 0; i < 30; ++i)
        EXPECT_EQ(StepShip(flight, s, body, 1.0 / 60.0, keys, 0.0, 0.0, 0.0, false), nullptr);
    const DVec3 cam = s.camera.GetWorldPosition();
    const DVec3 nav = body.center + s.nav.HoleRelative();
    EXPECT_NEAR(cam.x, nav.x, 1e-9);
    EXPECT_NEAR(cam.y, nav.y, 1e-9);
    EXPECT_NEAR(cam.z, nav.z, 1e-9);
}

// An orbit flown through the app's step (the camera rounded into the tiered position every
// frame, the hole off the origin) keeps its constants: the ship keeps its own unrounded state,
// and the camera's rounding neither feeds back into it nor re-seeds it.
TEST(ShipState, OrbitThroughTheNavKeepsItsConstants)
{
    Scene s;
    BlackHoleParams& body = s.HomeHole();
    body.center = DVec3(2.0, 1.0, 0.0);
    body.mass = 1.0;
    body.spin = 0.9;
    DVec3 x;
    const DVec4 p = test::EccentricOrbit(12.0, 0.5, body.mass, body.spin, 0.7, x);
    s.camera.SetLook(body.center + x, 0.0, 0.0, 0.0);
    FlightModel flight;
    SetFlightMode(flight, s.camera, true);
    flight.gravity  = true;
    flight.timeRate = 100.0f;
    const DVec4 u = physics::ShipFourVelocity(x, p, body.mass, body.spin);
    flight.mom = DVec3(u.y, u.z, u.w);
    bool keys[CameraKey_Count] = {};
    ASSERT_EQ(StepShip(flight, s, body, 0.1, keys, 0.0, 0.0, 0.0, false), nullptr);
    const test::OrbitConsts k0 = test::OrbitConstsOf(flight.ship, flight.p, body.mass, body.spin);
    for (int i = 0; i < 1000; ++i)                          // about 25 orbits
        ASSERT_EQ(StepShip(flight, s, body, 0.1, keys, 0.0, 0.0, 0.0, false), nullptr);
    const test::OrbitConsts k = test::OrbitConstsOf(flight.ship, flight.p, body.mass, body.spin);
    EXPECT_NEAR(flight.coast.at.tau + flight.coast.lag, 1001 * 10.0, 1e-9);   // one coast all along
    EXPECT_EQ(k.E, k0.E);
    EXPECT_NEAR(k.Lz / k0.Lz, 1.0, test::LzRoundOff(flight.coast.steps));
    EXPECT_NEAR(k.Q / k0.Q, 1.0, 1e-12);
    // The camera shows the ship, to the tiered position's rounding.
    EXPECT_LT(glm::length(s.camera.GetWorldPosition() - body.center - flight.ship), 1e-12 * glm::length(flight.ship));
}

TEST(ShipState, RestartStopsTheShipAndPlacesTheNav)
{
    Scene s;
    FlightModel flight;
    flight.mom = DVec3(0.1, 0.0, 0.0);
    RestartShipAt(flight, s, DVec3(0.0, -25.0, 4.0));
    EXPECT_EQ(flight.mom, DVec3(0.0));
    EXPECT_NEAR(s.nav.HoleRelative().y, -25.0, 1e-9);
    EXPECT_NEAR(s.nav.HoleRelative().z, 4.0, 1e-9);
}

TEST(ShipState, FlyToStarStopsShortFacingIt)
{
    Scene s;
    BlackHoleParams& body = s.HomeHole();
    s.camera.SetLook(body.center + DVec3(0.0, -50.0, 0.0), 0.0, 0.0, 0.0);
    SyncNav(s, body);
    universe::NearStarInfo star{};
    star.distPc   = 2.0;
    star.rel      = DVec3(2.0, 0.0, 0.0);                 // +x, 2 pc away
    star.radiusPc = 1e-8;
    const DVec3 before = s.camera.GetWorldPosition();
    FlightModel flight;
    const std::string msg = FlyToStar(flight, s, body, star);
    EXPECT_EQ(msg.rfind("Flying to ", 0), 0u);
    const DVec3 moved = s.camera.GetWorldPosition() - before;
    const double standoffPc = 5.0 / universe::kAuPerPc;   // 200 radii are less than 5 AU here
    EXPECT_NEAR(moved.x / s.nav.UnitsPerPc(), 2.0 - standoffPc, 1e-9);
    EXPECT_NEAR(moved.y, 0.0, 1e-6);
    EXPECT_NEAR(s.camera.GetYaw(), 0.0, 1e-12);            // facing +x
}

TEST(ShipState, AutopilotFliesTheRelativisticMidpointAndStopsAtFiveAu)
{
    Scene s;
    auto& body = s.HomeHole();
    s.camera.SetLook(body.center + DVec3(0,-50,0), 0, 0, 0);
    FlightModel f;
    f.SetEnabled(true);
    universe::NearStarInfo star;
    star.rel = DVec3(0,0,2);
    const auto start = s.camera.GetWorldPosition();
    EngageCourse(f, s, body, star);
    ASSERT_TRUE(f.course.Active());
    EXPECT_EQ(start, s.camera.GetWorldPosition());
    const double leg = (2 - 5 / universe::kAuPerPc) * s.nav.UnitsPerPc();
    const double half = std::acosh(1 + f.thrust * leg / 2) / f.thrust / f.timeRate;
    bool keys[CameraKey_Count] = {};
    ASSERT_EQ(StepShip(f,s,body,half,keys,0,0,0,false), nullptr);
    EXPECT_NEAR(f.lastMove.z, leg/2, leg * 1e-12);
    EXPECT_NEAR(std::hypot(1., glm::length(f.mom)), 1 + f.thrust * leg / 2, leg * 1e-12);
    ASSERT_NE(StepShip(f,s,body,half+1,keys,0,0,0,false), nullptr);
    EXPECT_FALSE(f.course.Active());
    EXPECT_EQ(f.mom, DVec3(0));
    EXPECT_NEAR((s.camera.GetWorldPosition()-start).z, leg, leg * 1e-12);
}

TEST(ShipState, AutopilotBrakesTransverseMotionAndTracksTheStarAcrossFrames)
{
    Scene s;
    auto& body = s.HomeHole();
    s.camera.SetLook(body.center + DVec3(0,-50,0), 0, 0, 0);
    FlightModel f;
    f.SetEnabled(true);
    f.thrust = 1;
    f.timeRate = 30;
    f.mom = DVec3(0,100,0);
    universe::NearStarInfo star;
    star.rel = DVec3(1,0,0);
    star.radiusPc = 1e-6;
    EngageCourse(f,s,body,star);
    ASSERT_EQ(f.course.phase, StarCourse::Phase::Arrest);
    bool keys[CameraKey_Count] = {};
    DVec3 offset = f.course.target;
    for (int i = 0; i < 500 && f.course.Active(); ++i)
    {
        StepShip(f,s,body,0.037,keys,1,0,0,false);
        offset -= f.lastMove;
    }
    EXPECT_FALSE(f.course.Active());
    EXPECT_EQ(f.mom, DVec3(0));
    EXPECT_NEAR(glm::length(offset)/s.nav.UnitsPerPc(), 200 * star.radiusPc, 1e-12);
}

TEST(ShipState, ManualOverrideKeepsMomentumAndGravityBlocksEngagement)
{
    Scene s;
    auto& body = s.HomeHole();
    FlightModel f;
    f.SetEnabled(true);
    universe::NearStarInfo star;
    star.rel = DVec3(2,0,0);
    f.gravity = true;
    EngageCourse(f,s,body,star);
    EXPECT_FALSE(f.course.Active());
    f.gravity = false;
    EngageCourse(f,s,body,star);
    bool keys[CameraKey_Count] = {};
    StepShip(f,s,body,1,keys,0,0,0,false);
    ASSERT_TRUE(f.course.Active());
    const double before = glm::length(f.mom);
    StepShip(f,s,body,0.1,keys,0,0,0,true);
    EXPECT_FALSE(f.course.Active());
    EXPECT_LT(glm::length(f.mom), before);
    EXPECT_GT(glm::length(f.mom), 0);
}

TEST(ShipState, LongTransferCoastsAtTheGammaLimitAndDisengagesOnRelocation)
{
    Scene s;
    auto& body = s.HomeHole();
    body.bhLog10SolarMass = 0;
    s.camera.SetLook(body.center + DVec3(0,-50,0), 0, 0, 0);
    FlightModel f;
    f.SetEnabled(true);
    f.thrust = 2;
    universe::NearStarInfo star;
    star.rel = DVec3(3,0,0);
    EngageCourse(f,s,body,star);
    ASSERT_GT(f.course.cruise, 0);
    bool keys[CameraKey_Count] = {};
    StepShip(f,s,body,(f.course.burn + 1) / f.timeRate,keys,0,0,0,false);
    ASSERT_EQ(f.course.phase, StarCourse::Phase::Cruise);
    EXPECT_NEAR(f.mom.x / FlightModel::kMaxGamma, 1, 1e-12);
    s.camera.SetPosition(DVec3(100,0,0));
    StepShip(f,s,body,0,keys,0,0,0,false);
    EXPECT_FALSE(f.course.Active());
}

TEST(ShipState, HomeOrbitIsCircularAndPrograde)
{
    for (double spin : {-0.9, 0., 0.9})
    {
        Scene s;
        auto& b = s.HomeHole();
        b.spin = spin;
        FlightModel f;
        HomeOrbit(f,s,b);
        bool keys[CameraKey_Count] = {};
        for (int i=0; i<500; ++i)
        {
            ASSERT_EQ(StepShip(f,s,b,.1,keys,0,0,0,false),nullptr);
            EXPECT_NEAR(glm::length(f.ship),std::hypot(12*b.mass,spin),1e-6);
        }
    }
}

TEST(ShipState, WarpClearsTurnsChargesAndStopsWithRealBurns)
{
    Scene s;
    auto& b = s.HomeHole();
    FlightModel f;
    f.SetEnabled(true);
    s.camera.SetLook(b.center+DVec3(40,0,0),0,0,0);
    universe::NearStarField field;
    universe::NearStarInfo star;
    star.rel = DVec3(-1,.1,.2);
    star.radiusPc = 1e-8;
    EngageWarp(f,s,b,field,star,-1);
    ASSERT_TRUE(f.course.Warping());
    const double standoff = f.course.standoff;
    DVec3 rel = f.course.target;
    bool keys[CameraKey_Count] = {};
    bool fired=false, charged=false, reversed=false;
    double peak=0;
    for (int i=0; i<3000 && f.course.Active(); ++i)
    {
        StepShip(f,s,b,1./60,keys,0,0,0,false);
        rel -= f.lastMove;
        if (f.course.stage == StarCourse::Stage::Clear && f.mom.x>0) fired=true;
        if (f.course.stage == StarCourse::Stage::Charge)
        {
            charged=true;
            EXPECT_GT(glm::length(f.mom),0);
        }
        if (glm::dot(f.course.force,f.mom)<0) reversed=true;
        peak=std::max(peak,glm::length(f.mom));
    }
    EXPECT_TRUE(fired && charged && reversed);
    EXPECT_GT(peak,20);
    EXPECT_FALSE(f.course.Active()) << f.course.action;
    EXPECT_EQ(f.mom,DVec3(0));
    EXPECT_NEAR(glm::length(rel),standoff,1e-6);
    DVec3 front,right,up;
    s.camera.GetBasis(front,right,up);
    const double angle = std::acos(glm::dot(front,glm::normalize(rel)));
    EXPECT_GT(angle,.03);
    EXPECT_LT(angle,.065);
}

TEST(ShipState, LocalAutoBrakeStopsOnRelease)
{
    Scene s;
    auto& b = s.HomeHole();
    FlightModel f;
    f.SetEnabled(true);
    f.assist = true;
    bool keys[CameraKey_Count] = {};
    keys[CameraKey_Forward] = true;
    StepShip(f,s,b,.05,keys,0,0,0,false);
    EXPECT_GT(glm::length(f.mom),0);
    keys[CameraKey_Forward] = false;
    StepShip(f,s,b,.1,keys,0,0,0,false);
    EXPECT_EQ(f.mom,DVec3(0));
}

TEST(ShipState, GeneratedPlanetIsVisibleAtWarpArrival)
{
    Scene s;
    auto& b = s.HomeHole();
    FlightModel f;
    f.SetEnabled(true);
    s.camera.SetLook(b.center+DVec3(50,0,0),0,0,0);
    SyncNav(s,b);
    universe::NearStarField field;
    universe::NearStarBuffer buffer;
    const auto refresh = [&] {
        field.Build(universe::MilkyWay(), s.nav.GalaxyModelPositionPc(), s.nav.GalaxyToTierMatrix(),
                    30,universe::kNearStarBins,buffer);
        return field.Nearest(s.nav.GalaxyModelPositionPc(),s.nav.GalaxyToTierMatrix(),1);
    };
    auto stars = refresh();
    ASSERT_FALSE(stars.empty());
    FlyToStar(f,s,b,stars.front());
    SyncNav(s,b);
    stars = refresh();
    ASSERT_FALSE(stars.empty());
    const auto planets = field.Planets(stars.front().id);
    ASSERT_FALSE(planets.empty());
    const double radius = planets.front().body.radiusKm*1000/universe::kMetersPerPc;
    EngageWarp(f,s,b,field,stars.front(),0);
    ASSERT_TRUE(f.course.Warping());
    const double intended = f.course.standoff/f.course.unitsPc;
    const auto startModel = s.nav.GalaxyModelPositionPc();
    const auto startLocal = s.nav.HoleRelative();
    const auto destination = f.course.target;
    bool keys[CameraKey_Count] = {};
    for (int i=0; i<1500 && f.course.Active(); ++i)
        StepShip(f,s,b,.047,keys,0,0,0,false);
    const DVec3 delta = (s.nav.HoleRelative()-startLocal)/s.nav.UnitsPerPc();
    const DVec3 remaining = destination/s.nav.UnitsPerPc()-delta;
    EXPECT_NEAR(glm::length(remaining),intended,1e-13);
    // Isolate cancellation in the difference of two galactic positions.
    // Each model coordinate uses a three-term dot product after translation.
    const DVec3 modelDelta = s.nav.GalaxyToTierMatrix()*(s.nav.GalaxyModelPositionPc()-startModel);
    const double roundoff = 8*std::numeric_limits<double>::epsilon()*glm::length(startModel);
    EXPECT_LT(glm::length(modelDelta-delta),roundoff);
    ASSERT_FALSE(f.course.Active()) << f.course.action;
    refresh();
    ASSERT_EQ(buffer.bodies[0].id,planets.front().body.id);
    const auto local=localflight::Select(s.nav,b,&field,0);
    EXPECT_EQ(local.id,planets.front().body.id.value);
    EXPECT_NEAR(glm::length(local.radial)/s.nav.UnitsPerPc(),intended,4e-12);
    OrbitalMaps maps;
    OrbitalMaps::Residency resident{};
    const auto firstWord = buffer.count*8;
    std::vector<uint32_t> words((buffer.ByteSize()+OrbitalMaps::bytes)/4);
    const auto deadline = std::chrono::steady_clock::now()+std::chrono::seconds(60);
    for (auto size : {128u,OrbitalMaps::width})
    {
        while (!maps.Update(field,buffer))
        {
            ASSERT_LT(std::chrono::steady_clock::now(),deadline);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        buffer.Write(words.data());
        maps.Write(buffer,words.data(),firstWord,resident);
        const size_t base = buffer.StarOffset()/4;
        float tag;
        std::memcpy(&tag,&words[base+buffer.bodies[0].record*8+4],sizeof(tag));
        ASSERT_LT(tag,0);
        const auto start = base+static_cast<size_t>(-tag);
        ASSERT_LT(start,words.size());
        EXPECT_EQ(words[start],size);
        const auto first = words.begin()+start+1;
        EXPECT_NE(*std::max_element(first,first+size*size/2),0u);
    }
    DVec3 front,right,up;
    s.camera.GetBasis(front,right,up);
    for (size_t i=0; i<buffer.stars.size(); i+=8)
    {
        const float* item = buffer.stars.data()+i;
        if (std::abs(item[3]+radius)>radius*1e-6) continue;
        const DVec3 centre(item[0],item[1],item[2]);
        EXPECT_NEAR(glm::length(centre),intended,4e-12);
        // The packed float centre must agree with the model-frame displacement.
        EXPECT_LT(glm::length(centre-(remaining+delta-modelDelta)),
                  2*std::numeric_limits<float>::epsilon()*intended);
        const double angle = std::acos(glm::dot(front,glm::normalize(centre)));
        EXPECT_GT(angle,.025);
        EXPECT_LT(angle,.07);
        return;
    }
    FAIL() << "Planet absent from near buffer";
}

TEST(ShipState, MovingDepartureCoastsThroughChargeAndOverrideKeepsVelocity)
{
    Scene s;
    auto& body = s.HomeHole();
    s.camera.SetLook(body.center+DVec3(50,0,0),0,0,0);
    FlightModel f;
    f.SetEnabled(true);
    f.mom = DVec3(.2,.1,0);
    bool keys[CameraKey_Count] = {};
    const auto step = [&] { StepShip(f,s,body,.02,keys,0,0,0,false); };
    step();
    EXPECT_EQ(f.mom,DVec3(.2,.1,0));
    universe::NearStarInfo star;
    star.rel = DVec3(2,1,0);
    EngageWarp(f,s,body,{},star,-1);
    using Stage = StarCourse::Stage;
    int charging = 0;
    for (int i=0; i<500 && f.course.stage!=Stage::Transit; ++i)
    {
        step();
        EXPECT_EQ(f.mom,DVec3(.2,.1,0));
        EXPECT_NEAR(f.lastMove.x,.02,1e-14);
        if (f.course.stage==Stage::Charge) ++charging;
    }
    ASSERT_GT(charging,60);
    ASSERT_EQ(f.course.stage,Stage::Transit);
    EXPECT_GE(f.course.duration/f.timeRate,3.);
    EXPECT_LE(f.course.duration/f.timeRate,5.);
    for (int i=0; i<30; ++i) step();
    const double rapidity = std::asinh(glm::length(f.mom));
    ASSERT_GT(rapidity,1);
    StepShip(f,s,body,.02,keys,0,0,0,true);
    EXPECT_FALSE(f.course.Active());
    EXPECT_NEAR(std::asinh(glm::length(f.mom)),rapidity-f.thrust*.02*f.timeRate,1e-12);
    const auto coasting = f.mom;
    step();
    EXPECT_EQ(coasting,f.mom);
}

TEST(ShipState, TransverseEntryReachesHomeWithOneTerminalBrake)
{
    for (const double dt : {.016, .073})
    {
        Scene s;
        auto& b = s.HomeHole();
        FlightModel f;
        f.SetEnabled(true);
        f.mom = DVec3(.02,.31,.04);
        s.camera.SetLook(b.center+DVec3(800,0,0),0,0,0);
        EngageWarp(f,s,b,{}, {},-2);
        bool keys[CameraKey_Count] = {};
        bool retro = false;
        for (int i=0; i<4000 && f.course.Active(); ++i)
        {
            const auto stage = f.course.stage;
            StepShip(f,s,b,dt,keys,0,0,0,false);
            if (stage==StarCourse::Stage::Approach) retro = true;
            if (!retro) ASSERT_GT(glm::length(f.mom),0);
        }
        EXPECT_TRUE(retro);
        EXPECT_FALSE(f.course.Active());
        EXPECT_EQ(glm::length(f.mom),0);
        EXPECT_NEAR(glm::length(s.nav.HoleRelative()),30*b.mass,1e-7);
    }
}

TEST(ShipState, GuidanceCarriesSpinThroughBoresight)
{
    for (bool warp : {false,true})
    {
        Scene s;
        auto& b = s.HomeHole();
        s.camera.SetLook(b.center+DVec3(50,0,0),0,0,0);
        FlightModel f;
        f.SetEnabled(true);
        f.spin = DVec3(.3,0,0);
        universe::NearStarInfo star;
        star.rel = DVec3(0,1,0);
        if (warp) EngageWarp(f,s,b,{},star,-1);
        else EngageCourse(f,s,b,star);
        DVec3 front,right,up;
        s.camera.GetBasis(front,right,up);
        ASSERT_NEAR(front.x,1,1e-12);
        ASSERT_DOUBLE_EQ(f.spin.x,.3);
        bool keys[CameraKey_Count] = {};
        StepShip(f,s,b,.05,keys,0,0,0,false);
        s.camera.GetBasis(front,right,up);
        // Even maximum countertorque needs 300 ms to arrest this spin.
        EXPECT_GE(f.spin.x,.25-1e-12);
        EXPECT_GT(std::acos(front.x),.012);
        EXPECT_LT(std::acos(front.x),.018);
    }
}

TEST(ShipState, DepartureRampsJetsOutwardBeforeTurningAft)
{
    for (double dt : {1./30,1./120})
    {
        Scene s;
        auto& b = s.HomeHole();
        s.camera.SetLook(b.center+DVec3(50,0,0),PI,0,0);
        FlightModel f;
        f.SetEnabled(true);
        universe::NearStarInfo star;
        star.rel = DVec3(0,1,0);
        EngageWarp(f,s,b,{},star,-1);
        bool keys[CameraKey_Count] = {};
        const double expected = (f.course.duration-f.course.ramp)*f.thrust;
        double peak = 0;
        for (int i=0; i<2000 && f.course.stage==StarCourse::Stage::Clear; ++i)
        {
            StepShip(f,s,b,dt,keys,0,0,0,false);
            EXPECT_GT(f.lastMove.x,0);
            EXPECT_LE(glm::length(f.spin),.56+1e-12);
            if (!i) EXPECT_LT(f.course.power,.05);
            peak = std::max(peak,f.course.power);
        }
        ASSERT_EQ(f.course.stage,StarCourse::Stage::Align);
        EXPECT_GT(peak,.95);
        EXPECT_LT(f.course.power,.05);
        EXPECT_NEAR(std::asinh(f.mom.x),expected,1e-11);
    }
}

TEST(Cabin, EyeTranslationProducesInverseDepthParallax)
{
    CabinPose pose;
    const auto frontPlane = pose.Project(800,450,400);
    const auto backPlane = pose.Project(800,450,800);
    EXPECT_EQ(frontPlane,backPlane);
    pose.eye=Vec4(40,-20,0,0);
    const auto closeShift=pose.Project(800,450,400)-frontPlane;
    const auto distantShift=pose.Project(800,450,800)-backPlane;
    EXPECT_NEAR(closeShift.x*1600,-80,.001);
    EXPECT_NEAR(closeShift.y*900,40,.001);
    EXPECT_LT(glm::length(closeShift-2.f*distantShift),1e-6f);
}

TEST(Cabin, MovingPartsHaveDepthAndRemainAheadOfNearClip)
{
    const auto vertices=BuildCabinMesh();
    ASSERT_FALSE(vertices.empty());
    ASSERT_EQ(vertices.size()%3,0u);
    std::array<bool,3> parts{};
    for (const auto& v : vertices)
    {
        ASSERT_GT(v.position.z,52+80);
        ASSERT_NEAR(glm::length(v.normal),1.f,1e-5f);
        if (v.finish.w>=4 && v.finish.w<=6) parts[static_cast<size_t>(v.finish.w)-4]=true;
    }
    EXPECT_TRUE(parts[0] && parts[1] && parts[2]);
}

TEST(LocalFlight, FineControlDependsOnMassClearanceAndClosingRate)
{
    localflight::Body body{DVec3(2,0,0),1e-6,1,1,"MOON"};
    const auto scale=[&](double radial) {
        return localflight::Authority(body,DVec3(radial,0,0),.003,5);
    };
    const double fine=scale(0);
    EXPECT_GT(fine,0);
    EXPECT_LT(fine,1);
    EXPECT_DOUBLE_EQ(scale(-.2),1.);
    EXPECT_DOUBLE_EQ(scale(.2),fine);
    body.mu*=4;
    EXPECT_GT(scale(0),fine);
    body.radial.x=30;
    EXPECT_DOUBLE_EQ(scale(0),1.);
}

TEST(LocalFlight, OrbitTracksLocalVerticalAndReleasesOnEscapeWithoutTurning)
{
    Scene scene;
    auto& b=scene.HomeHole();
    scene.camera.SetLook(b.center+DVec3(500,0,0),0,0,0);
    FlightModel f;
    f.SetEnabled(true);
    f.gravity=true;
    f.local={DVec3(0,10,0),.001,1,5,"MOON"};
    f.mom=DVec3(.01,0,0);
    f.bound=localflight::Orbit(f);
    ASSERT_FALSE(f.Inertial());
    DVec3 front,right,up;
    scene.camera.GetBasis(front,right,up);
    double pitch,roll,heading;
    f.Attitude(scene.camera,b,pitch,roll,heading);
    EXPECT_NEAR(pitch,0,1e-9);
    EXPECT_NEAR(std::abs(roll),PI/2,1e-9);
    bool keys[CameraKey_Count]={};
    const double period=2*PI*10/.01;
    for (int i=0;i<1024;++i)
    {
        f.Update(scene.camera,b,period/(1024*f.timeRate),keys,0,0,0,false);
        f.local.radial+=f.lastMove;
        ASSERT_TRUE(localflight::Orbit(f));
    }
    // Velocity Verlet phase error over one orbit is O(2*pi*(omega*dt)^2).
    EXPECT_LT(glm::length(f.local.radial-DVec3(0,10,0)),10*2*PI*std::pow(2*PI/1024,2));
    f.mom=DVec3(.02,0,0);
    f.bound=localflight::Orbit(f);
    EXPECT_TRUE(f.Inertial());
    f.mom=DVec3(0,-.005,0);
    EXPECT_FALSE(localflight::Orbit(f));
    DVec3 after;
    scene.camera.GetBasis(after,right,up);
    EXPECT_EQ(front,after);
}

TEST(LocalFlight, HomeOrbitLocksAndGravityOffClearsTheHorizon)
{
    Scene s;
    FlightModel f;
    auto& b=s.HomeHole();
    HomeOrbit(f,s,b);
    bool keys[CameraKey_Count]={};
    StepShip(f,s,b,.01,keys,0,0,0,false);
    EXPECT_FALSE(f.Inertial());
    f.gravity=false;
    StepShip(f,s,b,.01,keys,0,0,0,false);
    EXPECT_TRUE(f.Inertial());
}

TEST(LocalFlight, ManualSprintAndBrakeBypassFineControl)
{
    Scene s;
    auto& b=s.HomeHole();
    FlightModel f;
    f.SetEnabled(true);
    s.camera.SetLook(b.center+DVec3(10,0,0),0,0,0);
    f.throttleScale=.01;
    bool keys[CameraKey_Count]={};
    keys[CameraKey_Forward]=true;
    f.Update(s.camera,b,.1,keys,0,0,0,false);
    const double impulse=.1*f.thrust*f.timeRate;
    EXPECT_NEAR(std::asinh(glm::length(f.mom)),.01*impulse,1e-12);
    keys[CameraKey_Sprint]=true;
    f.Update(s.camera,b,.1,keys,0,0,0,false);
    EXPECT_NEAR(std::asinh(glm::length(f.mom)),4.01*impulse,1e-12);
    keys[CameraKey_Sprint]=keys[CameraKey_Forward]=false;
    f.Update(s.camera,b,.1,keys,0,0,0,true);
    EXPECT_NEAR(std::asinh(glm::length(f.mom)),3.01*impulse,1e-12);
}
