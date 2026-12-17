// App/State/Ship.h: flight mode, the flight step that keeps the camera and the tiered nav
// together, the restart after a preset, and the jump to a generated star.

#include "App/FlightModel.h"
#include "App/State/Scene.h"
#include "App/State/Ship.h"
#include "Universe/NearStars.h"
#include "ShipOrbitReference.h"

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
