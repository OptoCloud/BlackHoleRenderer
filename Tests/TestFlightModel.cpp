// Flight mode's ship (App/FlightModel.h): thruster input, stabilised RCS, gravity.

#include <gtest/gtest.h>

#include "App/FlightModel.h"
#include "Physics/KerrSchild.h"
#include "Physics/Ship.h"
#include "ShipOrbitReference.h"

using namespace bhr;

namespace {

struct Rig
{
    Camera          cam;
    BlackHoleParams bp;
    FlightModel     ship;
    bool            keys[CameraKey_Count] = {};

    explicit Rig(const DVec3& pos, double yaw = 0.0)
    {
        bp.mass = 1.0; bp.spin = 0.6; bp.center = DVec3(0.0);
        cam.SetLook(pos, yaw, 0.0);
        ship.SetEnabled(true);
    }
    bool Step(double dt = 1.0 / 60.0, double mdx = 0.0, double rollDir = 0.0, bool brake = false)
    {
        return ship.Update(cam, bp, dt, keys, mdx, 0.0, rollDir, brake);
    }
};

} // namespace

// Without gravity: thrust builds speed that persists, the speed never reaches c, and the
// brake brings the ship to rest and holds it there.
TEST(FlightModel, ThrustPersistsAndNeverReachesLightSpeed)
{
    Rig r(DVec3(500.0, 0.0, 0.0));
    r.ship.thrust = 0.24f; r.ship.timeRate = 50.0f;     // rapidity 0.2 per frame, 6 in all
    r.keys[CameraKey_Forward] = true;
    double last = 0.0;
    for (int i = 0; i < 30; ++i)
    {
        r.Step();
        const double v = r.ship.Speed(r.cam, r.bp);
        EXPECT_LT(v, 1.0);
        EXPECT_GE(v, last - 1e-12);
        last = v;
    }
    EXPECT_GT(last, 0.9999);                    // tanh(6); far beyond that a double rounds the speed to 1
    r.keys[CameraKey_Forward] = false;
    const DVec3 before = r.cam.GetWorldPosition();
    r.Step();
    EXPECT_GT(glm::length(r.cam.GetWorldPosition() - before), 1.0);     // still coasting
    for (int i = 0; i < 80; ++i) r.Step(1.0 / 60.0, 0.0, 0.0, true);
    EXPECT_EQ(glm::length(r.ship.mom), 0.0);
    const DVec3 rest = r.cam.GetWorldPosition();
    r.Step();
    EXPECT_EQ(glm::length(r.cam.GetWorldPosition() - rest), 0.0);
}

// Stabilised RCS damps the ship's spin; switched off, the spin stays.
// Without gravity the camera's 4-velocity must exist at every speed and place: unit timelike,
// future-directed, with gamma = sqrt(1 + |mom|^2) against the slice-normal observer. Near the
// hole at 0.999c the old (1, v) normalised with the curved metric went spacelike and was
// dropped (u = 0), which switched the aberration and Doppler off.
TEST(FlightModel, GravityOffFourVelocityExistsNearLightSpeedNearTheHole)
{
    const double M = 1.0, a = 0.6;
    const double gam = 1.0 / std::sqrt(1.0 - 0.999 * 0.999);
    const DVec3 dirs[] = {DVec3(1, 0, 0), DVec3(-1, 0, 0), DVec3(0, 1, 0), DVec3(0.3, -0.4, 0.866)};
    const DVec3 places[] = {DVec3(4.0, 0.0, 0.5), DVec3(0.0, -6.0, 1.0), DVec3(500.0, 0.0, 0.0)};
    for (const DVec3& x : places)
        for (const DVec3& d0 : dirs)
        {
            const DVec3 mom = glm::normalize(d0) * (gam * 0.999);
            const DVec4 u = physics::FlatShipFourVelocity(x, mom, M, a);
            const DMat4 g = physics::Metric<double>(x, M, a);
            double uu = 0.0, un = 0.0;
            const physics::KSDataT<double> k = physics::EvalKS<double>(x, M, a);
            const double sN = std::sqrt(1.0 + k.f);
            const DVec4 uN(sN, -k.f * k.l_up[1] / sN, -k.f * k.l_up[2] / sN, -k.f * k.l_up[3] / sN);
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 4; ++j) { uu += g[i][j] * u[i] * u[j]; un += g[i][j] * u[i] * uN[j]; }
            EXPECT_NEAR(uu, -1.0, 1e-9);
            EXPECT_GT(u.x, 0.0);
            EXPECT_NEAR(-un, gam, 1e-9 * gam);
        }
    // Far away it is special relativity in the scene's axes: u = gamma (1, v).
    const DVec3 mom(0.0, gam * 0.999, 0.0);
    const DVec4 u = physics::FlatShipFourVelocity(DVec3(1e6, 0.0, 0.0), mom, M, a);
    EXPECT_NEAR(u.x, gam, 1e-4);
    EXPECT_NEAR(u.z, gam * 0.999, 1e-4);
}

TEST(FlightModel, StabilisedRcsDampsSpinOnlyWhenOn)
{
    Rig a(DVec3(100.0, 0.0, 0.0)), b(DVec3(100.0, 0.0, 0.0));
    b.ship.stabilize = false;
    for (int i = 0; i < 30; ++i) { a.Step(1.0 / 60.0, 0.0, 1.0); b.Step(1.0 / 60.0, 0.0, 1.0); }   // roll key held
    const double spunA = std::abs(a.ship.spin.z), spunB = std::abs(b.ship.spin.z);
    EXPECT_GT(spunB, spunA);                    // damping already acts while thrusting
    for (int i = 0; i < 240; ++i) { a.Step(); b.Step(); }
    EXPECT_LT(std::abs(a.ship.spin.z), 0.01 * spunA);
    EXPECT_DOUBLE_EQ(std::abs(b.ship.spin.z), spunB);
    EXPECT_NE(b.cam.GetRoll(), 0.0);
}

// With gravity a ship released at rest falls toward the hole; without, it stays.
TEST(FlightModel, GravityMakesAShipAtRestFall)
{
    Rig g(DVec3(20.0, 0.0, 2.0)), f(DVec3(20.0, 0.0, 2.0));
    g.ship.gravity = true;
    const double r0 = physics::KerrRadius<double>(g.cam.GetWorldPosition(), g.bp.spin);
    for (int i = 0; i < 600; ++i) { EXPECT_FALSE(g.Step()); f.Step(); }
    EXPECT_LT(physics::KerrRadius<double>(g.cam.GetWorldPosition(), g.bp.spin), r0 - 1.0);
    EXPECT_NEAR(physics::KerrRadius<double>(f.cam.GetWorldPosition(), f.bp.spin), r0, 1e-12);
    EXPECT_GT(g.ship.tau, 0.0);
    EXPECT_GT(g.ship.Speed(g.cam, g.bp), 0.0);
}

// Falling in ends the flight at the horizon: Update reports it once, gravity is off and
// the ship is stopped just outside.
TEST(FlightModel, ReachingTheHorizonStopsTheFlight)
{
    Rig r(DVec3(3.0, 0.0, 0.3));
    r.ship.gravity = true;
    r.ship.timeRate = 20.0f;
    bool reached = false;
    for (int i = 0; i < 2000 && !reached; ++i) reached = r.Step();
    ASSERT_TRUE(reached);
    EXPECT_FALSE(r.ship.gravity);
    EXPECT_EQ(glm::length(r.ship.mom), 0.0);
    const double rH = physics::OuterHorizon<double>(r.bp.mass, r.bp.spin);
    EXPECT_GT(physics::KerrRadius<double>(r.cam.GetWorldPosition(), r.bp.spin), rH);
    EXPECT_FALSE(r.Step());                     // reported once
}

// The HUD reference "the hole": looking straight at the hole is pitch -90 there, and
// levelling makes the ship's up point away from the hole.
TEST(FlightModel, HoleReferenceAttitudeAndLevel)
{
    Rig r(DVec3(30.0, 0.0, 0.0), 3.14159265358979323846);       // looking at the hole along -x
    r.ship.hudFrame = 1;
    double pitch, roll, hdg;
    r.ship.Attitude(r.cam, r.bp, pitch, roll, hdg);
    EXPECT_NEAR(pitch, -90.0, 1e-6);
    // Look along +y (tangentially), roll the ship, then level: up must be radial again.
    r.cam.SetLook(DVec3(30.0, 0.0, 0.0), 1.5707963267948966, 0.0, 0.7);
    r.ship.Level(r.cam, r.bp);
    DVec3 f, right, up;
    r.cam.GetBasis(f, right, up);
    EXPECT_NEAR(glm::dot(up, DVec3(1.0, 0.0, 0.0)), 1.0, 1e-9);
    r.ship.Attitude(r.cam, r.bp, pitch, roll, hdg);
    EXPECT_NEAR(pitch, 0.0, 1e-9);
    EXPECT_NEAR(roll, 0.0, 1e-9);
}

// Thrusting far past what a double can show as v: the deficit 1 - v stays exact, speed stays
// below 1, and gamma is held at the cap instead of overflowing.
TEST(FlightModel, SpeedDeficitStaysExactNearLightSpeed)
{
    Rig r(DVec3(5000.0, 0.0, 0.0));
    r.ship.thrust = 4.0f; r.ship.timeRate = 50.0f;     // rapidity ~3.3 per frame
    r.keys[CameraKey_Forward] = true;
    double lastEps = 1.0;
    for (int i = 0; i < 20; ++i)
    {
        r.Step();
        const double eps = r.ship.SpeedDeficit(r.cam, r.bp);
        const double g   = r.ship.Gamma(r.cam, r.bp);
        EXPECT_GT(eps, 0.0);
        EXPECT_LE(eps, lastEps);
        EXPECT_NEAR(eps * g * g * 2.0, 1.0, 1e-3 + 2.0 / (g * g)) << "gamma " << g;   // 1 - v ~ 1 / (2 gamma^2)
        EXPECT_LE(g, FlightModel::kMaxGamma * (1.0 + 1e-12));
        EXPECT_TRUE(std::isfinite(r.ship.u.x));
        lastEps = eps;
    }
    EXPECT_GT(r.ship.Gamma(r.cam, r.bp), 1e11);
}

// A headset stick is an analog thrust: its length is the fraction of full thrust, it adds speed
// (it is not an absolute speed), and letting go keeps the speed.
TEST(FlightModel, AnalogStickThrustIsProportionalAndLettingGoKeepsTheSpeed)
{
    Rig half(DVec3(500.0, 0.0, 0.0)), full(DVec3(500.0, 0.0, 0.0));
    for (Rig* r : {&half, &full}) { r->ship.thrust = 0.05f; r->ship.timeRate = 5.0f; }
    const DVec3 dirHalf(0.5, 0.0, 0.0), dirFull(1.0, 0.0, 0.0);
    for (int i = 0; i < 60; ++i)
    {
        half.ship.Update(half.cam, half.bp, 1.0 / 60.0, half.keys, 0.0, 0.0, 0.0, false, &dirHalf);
        full.ship.Update(full.cam, full.bp, 1.0 / 60.0, full.keys, 0.0, 0.0, 0.0, false, &dirFull);
    }
    const double sHalf = glm::length(half.ship.mom), sFull = glm::length(full.ship.mom);
    EXPECT_GT(sHalf, 0.0);
    EXPECT_NEAR(sHalf / sFull, 0.5, 0.03);                 // half stick = half the speed gained (non-relativistic)

    // The stick released (zero vector): the speed stays, it does not fall to zero.
    const DVec3 none(0.0);
    for (int i = 0; i < 120; ++i)
        full.ship.Update(full.cam, full.bp, 1.0 / 60.0, full.keys, 0.0, 0.0, 0.0, false, &none);
    EXPECT_NEAR(glm::length(full.ship.mom), sFull, 1e-9);

    // A stick pushed the other way subtracts.
    const DVec3 back(-1.0, 0.0, 0.0);
    for (int i = 0; i < 30; ++i)
        full.ship.Update(full.cam, full.bp, 1.0 / 60.0, full.keys, 0.0, 0.0, 0.0, false, &back);
    EXPECT_LT(glm::length(full.ship.mom), sFull);
}

// The headset's HUD reads the attitude from the head's own axes: for the same view it must give what the
// camera version gives (both references: the disk plane and the hole's horizon).
TEST(FlightModel, AttitudeFromExplicitAxesMatchesTheCameraVersion)
{
    for (int frame = 0; frame <= 1; ++frame)
    {
        Rig r(DVec3(60.0, -35.0, 12.0), 0.7);
        r.cam.SetLook(DVec3(60.0, -35.0, 12.0), 0.7, 0.25, 0.4);
        r.cam.SwitchToFreeFly();
        r.ship.hudFrame = frame;
        double p1, r1, h1, p2, r2, h2;
        r.ship.Attitude(r.cam, r.bp, p1, r1, h1);
        DVec3 f, right, u;
        r.cam.GetBasis(f, right, u);
        r.ship.Attitude(f, u, r.cam.GetWorldPosition() - r.bp.center, p2, r2, h2);
        EXPECT_NEAR(p1, p2, 1e-6) << "frame " << frame;
        EXPECT_NEAR(r1, r2, 1e-6) << "frame " << frame;
        double dh = std::fmod(std::abs(h1 - h2), 360.0);
        EXPECT_LT(std::min(dh, 360.0 - dh), 1e-6) << "frame " << frame;
    }
}

namespace {

bool Finite(const DVec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool Finite(const DVec4& v) { return std::isfinite(v.x) && Finite(DVec3(v.y, v.z, v.w)); }

// Every part of the ship's state and the camera are finite.
::testing::AssertionResult ShipFinite(const Rig& r)
{
    if (r.ship.lastReset)
        return ::testing::AssertionFailure() << "the ship was reset";
    if (Finite(r.ship.mom) && Finite(r.ship.u) && Finite(r.ship.p) && Finite(r.ship.lastMove)
        && Finite(r.cam.GetWorldPosition()))
        return ::testing::AssertionSuccess();
    return ::testing::AssertionFailure() << "non-finite ship state";
}

} // namespace

// Full thrust, sprint and the top time rate with gravity on, then the brake: the state stays
// finite every frame and the ship ends at rest. (The Lorentz factor used to run past 1e14 and
// the brake then overflowed the momentum: the position went NaN and the view black.)
TEST(FlightModel, GravityOnExtremeThrustThenBrakeStaysFinite)
{
    Rig r(DVec3(50.0, 0.0, 0.0));
    r.ship.gravity = true; r.ship.thrust = 2.0f; r.ship.timeRate = 100.0f;
    r.keys[CameraKey_Forward] = r.keys[CameraKey_Sprint] = true;
    for (int i = 0; i < 20; ++i)
    {
        r.Step(0.1);
        ASSERT_TRUE(ShipFinite(r)) << "thrust frame " << i;
        EXPECT_LE(r.ship.Gamma(r.cam, r.bp), FlightModel::kMaxGammaGravity * (1.0 + 1e-9)) << "thrust frame " << i;
    }
    EXPECT_GT(r.ship.Gamma(r.cam, r.bp), 0.999 * FlightModel::kMaxGammaGravity);
    r.keys[CameraKey_Forward] = r.keys[CameraKey_Sprint] = false;
    for (int i = 0; i < 200; ++i)
    {
        r.Step(0.1, 0.0, 0.0, true);
        ASSERT_TRUE(ShipFinite(r)) << "brake frame " << i;
    }
    EXPECT_TRUE(r.ship.gravity);
    EXPECT_LT(r.ship.Speed(r.cam, r.bp), 1e-6);
}

// A ship handed a Lorentz factor of 3e14 with gravity on brakes to rest without a non-finite frame.
TEST(FlightModel, GravityOnBrakeFromAnExtremeLorentzFactorStaysFinite)
{
    Rig r(DVec3(500.0, 0.0, 0.0));
    r.ship.gravity = true;
    r.ship.thrust = 2.0f;
    r.ship.mom = DVec3(0.0, 3e14, 0.0);
    for (int i = 0; i < 300; ++i)
    {
        r.Step(1.0 / 60.0, 0.0, 0.0, true);
        ASSERT_TRUE(ShipFinite(r)) << "frame " << i;
    }
    EXPECT_LT(r.ship.Speed(r.cam, r.bp), 1e-6);
}

// At the gravity-off cap (gamma 1e12), switching gravity on and braking stays finite.
TEST(FlightModel, GravityOffCapThenGravityOnAndBrakeStaysFinite)
{
    Rig r(DVec3(5000.0, 0.0, 0.0));
    r.ship.thrust = 4.0f; r.ship.timeRate = 50.0f;
    r.keys[CameraKey_Forward] = true;
    for (int i = 0; i < 40; ++i) r.Step();
    ASSERT_GT(r.ship.Gamma(r.cam, r.bp), 0.999 * FlightModel::kMaxGamma);
    r.keys[CameraKey_Forward] = false;
    r.ship.gravity = true;
    for (int i = 0; i < 300; ++i)
    {
        r.Step(1.0 / 60.0, 0.0, 0.0, true);
        ASSERT_TRUE(ShipFinite(r)) << "frame " << i;
    }
    EXPECT_LT(r.ship.Speed(r.cam, r.bp), 1e-6);
}

// A state that went non-finite anyway is not handed to the camera: the ship stops where it was,
// Update says so, and the next frame flies normally.
TEST(FlightModel, ANonFiniteStateStopsTheShipWhereItWas)
{
    Rig r(DVec3(50.0, 0.0, 0.0));
    r.ship.gravity = true;
    r.Step();
    const DVec3 at = r.cam.GetWorldPosition();
    r.ship.coast.at.p = DVec3(std::nan(""));        // the coasting state the next frame continues
    r.ship.coast.next = physics::ShipStep{};
    EXPECT_FALSE(r.Step());
    EXPECT_TRUE(r.ship.lastReset);
    EXPECT_EQ(r.cam.GetWorldPosition(), at);
    EXPECT_EQ(glm::length(r.ship.mom), 0.0);
    EXPECT_EQ(r.ship.lastMove, DVec3(0.0));
    EXPECT_TRUE(r.ship.gravity);
    r.Step();
    EXPECT_FALSE(r.ship.lastReset);
    EXPECT_TRUE(ShipFinite(r));
    EXPECT_NE(r.cam.GetWorldPosition(), at);        // falling again
}

// ---- Orbits: with no force on the ship an established orbit keeps its parameters ----

namespace {

// A ship put on the orbit (x, p) with gravity on: the momentum handed over as the proper velocity
// the flight model seeds from.
void PutOnOrbit(Rig& r, const DVec3& x, const DVec4& p, double spin, float timeRate)
{
    r.bp.spin = spin;
    r.ship.gravity = true;
    r.ship.timeRate = timeRate;
    const DVec4 u = physics::ShipFourVelocity(x, p, r.bp.mass, spin);
    r.ship.mom = DVec3(u.y, u.z, u.w);
}

test::OrbitConsts ConstsOf(const Rig& r) { return test::OrbitConstsOf(r.ship.ship, r.ship.p, r.bp.mass, r.bp.spin); }

} // namespace

// Thrust off for 2000 frames (about 60 orbits of an inclined, eccentric orbit of a spinning
// hole): E is untouched, L_z moves by round-off, the mass shell and the Carter constant stay at
// round-off (order 6 at 256 steps per orbit is below it; Physics/ShipCoast.h). Then a burst of
// thrust changes the orbit, and the new one is kept just as well.
TEST(FlightModel, UnforcedOrbitKeepsItsConstants)
{
    DVec3 x;
    const DVec4 p = test::EccentricOrbit(12.0, 0.5, 1.0, 0.9, 0.7, x);
    Rig r(x);
    PutOnOrbit(r, x, p, 0.9, 100.0f);
    for (int burst = 0; burst < 2; ++burst)
    {
        r.Step(0.1);
        const test::OrbitConsts k0 = ConstsOf(r);
        const std::int64_t steps0 = r.ship.coast.steps;
        for (int i = 0; i < 2000; ++i)
            ASSERT_FALSE(r.Step(0.1));
        const test::OrbitConsts k = ConstsOf(r);
        EXPECT_EQ(k.E, k0.E) << burst;
        EXPECT_NEAR(k.Lz / k0.Lz, 1.0, test::LzRoundOff(r.ship.coast.steps - steps0)) << burst;
        EXPECT_NEAR(k.H, -0.5, 1e-13) << burst;
        EXPECT_NEAR(k.Q / k0.Q, 1.0, 1e-12) << burst;
        // Thrust prograde-ish for a few frames: a different orbit (higher energy).
        r.keys[CameraKey_Forward] = true;
        r.cam.SetLook(r.cam.GetWorldPosition(), 1.2, 0.1);
        for (int i = 0; i < 3; ++i) r.Step(0.1);
        r.keys[CameraKey_Forward] = false;
        EXPECT_NE(ConstsOf(r).E, k.E) << burst;
    }
}

// The orbit does not depend on the frame rate or the time rate: the same proper time flown in
// frames of 10 M, 1.25 M or 1/12 M puts the ship at the same place, to round-off.
TEST(FlightModel, OrbitIsIndependentOfFrameRateAndTimeRate)
{
    DVec3 x;
    const DVec4 p = test::EccentricOrbit(10.0, 0.4, 1.0, 0.6, 0.3, x);
    struct Run { double dt; float rate; int frames; };
    const Run runs[] = {{0.1, 100.0f, 60}, {0.05, 25.0f, 480}, {1.0 / 60.0, 5.0f, 7200}};
    DVec3 first(0.0);
    for (const Run& run : runs)
    {
        Rig r(x);
        PutOnOrbit(r, x, p, 0.6, run.rate);
        for (int i = 0; i < run.frames; ++i)
            ASSERT_FALSE(r.Step(run.dt));
        EXPECT_NEAR(r.ship.tau, 600.0, 1e-9) << run.dt;
        if (run.dt == runs[0].dt) { first = r.ship.ship; continue; }
        EXPECT_LT(glm::length(r.ship.ship - first), 1e-10 * glm::length(first)) << run.dt;
    }
}

TEST(FlightModel, BoostAndPartialBrakeTravelMatchTheWorldline)
{
    Rig r(DVec3(50,0,0));
    r.ship.thrust = .25f;
    r.ship.timeRate = 1;
    r.keys[CameraKey_Forward] = true;
    r.Step(2);
    const double leg = (std::cosh(.5)-1)/.25;
    EXPECT_NEAR(r.ship.lastMove.x, leg, 1e-13);
    r.keys[CameraKey_Forward] = false;
    const DVec3 stick(0);
    r.ship.Update(r.cam,r.bp,3,r.keys,0,0,0,true,&stick);
    EXPECT_NEAR(r.ship.lastMove.x, leg, 1e-13);
    EXPECT_EQ(r.ship.mom,DVec3(0));
}
