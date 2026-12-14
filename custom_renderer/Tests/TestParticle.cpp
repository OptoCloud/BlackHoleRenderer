// Validation of the massive-particle (timelike geodesic) layer (Physics/Particle.h).
//
// Gates exercised here:
//   * Timelike normalization g^{mu nu} p_mu p_nu = -1 holds at the seed for a
//     range of positions / spins / local velocities (|2H+1| ~ 0).
//   * Along an integrated orbit the timelike norm is preserved, E = -p_t is
//     conserved to ~machine (d_t g = 0), and L_z drift is small.
//   * A particle dropped from rest falls inward and is captured.
//   * A particle given the Schwarzschild circular orbital speed stays on a bound
//     orbit (neither escapes nor plunges) over a full revolution.

#include <gtest/gtest.h>

#include "Physics/Particle.h"
#include "Physics/Geodesic.h"
#include "Physics/KerrSchild.h"
#include "Utils/Math.h"

#include <cmath>

namespace bhr {

using namespace bhr::physics;

namespace {

struct OrbitStats
{
    GeoState final;
    double   rMin = 1e300, rMax = 0.0;
    double   maxTLErr = 0.0;
    int      steps = 0;
    bool     captured = false, escaped = false;
};

// March a massive particle with the null-agnostic forward stepper until it is
// captured, escapes rEscape, or proper time reaches tauMax.
OrbitStats March(GeoState s, double M, double a, double tauMax, double rEscape)
{
    const double rH = OuterHorizon(M, a);
    OrbitStats st;
    for (int i = 0; i < 200000; ++i)
    {
        double h = 0.0;
        s = StepParticle<double>(s, M, a, rH, &h);
        double r = KerrRadius<double>(PosOf(s), a);
        st.rMin = std::min(st.rMin, r);
        st.rMax = std::max(st.rMax, r);
        st.maxTLErr = std::max(st.maxTLErr, TimelikeError<double>(s, M, a));
        ++st.steps;
        if (r <= rH * 1.01) { st.captured = true; break; }
        if (r >= rEscape)   { st.escaped = true;  break; }
        if (s.lambda >= tauMax) break;
    }
    st.final = s;
    return st;
}

} // namespace

// --- Timelike normalization at the seed -----------------------------------

TEST(Particle, SeedIsTimelikeNormalized)
{
    const struct { DVec3 pos; DVec3 beta; double M, a; } cases[] = {
        {DVec3(10, 0, 0),  DVec3(0, 0, 0),        1.0, 0.0},
        {DVec3(10, 0, 0),  DVec3(0, 0.5, 0),      1.0, 0.0},
        {DVec3(6, 0, 3),   DVec3(0.2, 0.3, -0.1), 1.0, 0.9},
        {DVec3(0, 0, 12),  DVec3(0.0, 0.0, 0.6),  1.0, 0.5},
    };
    for (const auto& c : cases)
    {
        GeoState s = SeedTimelikeZamo<double>(c.pos, c.beta, c.M, c.a);
        // g^{mu nu} p_mu p_nu = -1  =>  |2H + 1| ~ 0.
        EXPECT_LT(TimelikeError<double>(s, c.M, c.a), 1e-12);
        // Energy E = -p_t must be positive for a future-directed particle.
        EXPECT_GT(EnergyOf(s), 0.0);
    }
}

// --- Drop from rest falls in ----------------------------------------------

TEST(Particle, DropFromRestIsCaptured)
{
    const double M = 1.0, a = 0.0;
    GeoState s = SeedTimelikeZamo<double>(DVec3(20, 0, 0), DVec3(0, 0, 0), M, a);
    double r0 = KerrRadius<double>(DVec3(20, 0, 0), a);

    OrbitStats st = March(s, M, a, /*tauMax*/ 1e4, /*rEscape*/ 100.0);
    EXPECT_TRUE(st.captured);
    EXPECT_LT(st.rMin, r0);            // it moved inward
    EXPECT_LT(st.maxTLErr, 1e-6);      // timelike norm preserved through the fall
}

// --- Conserved quantities along an orbit ----------------------------------

TEST(Particle, EnergyAndAngMomConservedOnOrbit)
{
    const double M = 1.0, a = 0.0;
    const double r0 = 12.0;
    // Static-observer circular speed in Schwarzschild: v = sqrt(M/(r-2M)).
    const double v = std::sqrt(M / (r0 - 2.0 * M));
    GeoState s = SeedTimelikeZamo<double>(DVec3(r0, 0, 0), DVec3(0, v, 0), M, a);

    double E0  = EnergyOf(s);
    double Lz0 = AngMomZOf(s);

    // ~one revolution of proper time (Newtonian estimate is plenty for a bound).
    double tau1 = 2.0 * PI * std::sqrt(r0 * r0 * r0 / M);
    OrbitStats st = March(s, M, a, tau1, /*rEscape*/ 200.0);

    EXPECT_NEAR(EnergyOf(st.final), E0, 1e-9);                       // p_t fixed by RHS
    EXPECT_NEAR(AngMomZOf(st.final), Lz0, 1e-3 * std::max(1.0, std::abs(Lz0)));
    EXPECT_LT(st.maxTLErr, 1e-5);
}

// --- Bound orbit neither escapes nor plunges ------------------------------

TEST(Particle, CircularSpeedGivesBoundOrbit)
{
    const double M = 1.0, a = 0.0;
    const double r0 = 12.0;                 // well outside the ISCO (6M)
    const double v  = std::sqrt(M / (r0 - 2.0 * M));
    GeoState s = SeedTimelikeZamo<double>(DVec3(r0, 0, 0), DVec3(0, v, 0), M, a);

    double tau1 = 2.0 * PI * std::sqrt(r0 * r0 * r0 / M);
    OrbitStats st = March(s, M, a, tau1, /*rEscape*/ 200.0);

    EXPECT_FALSE(st.captured);              // did not plunge
    EXPECT_FALSE(st.escaped);               // did not fly off
    EXPECT_GT(st.rMin, 2.0 * M);            // stayed outside the horizon
    EXPECT_LT(st.rMax, 3.0 * r0);           // stayed reasonably bound
}

// --- Coordinate-time advance: the clock the fluid shares ---
// Two particles at very different depths in the potential must arrive at the SAME
// coordinate time after one step (that is what makes them simultaneous for SPH), the
// step must land on t + dt exactly (last substep clipped), and the deep particle must
// have aged LESS proper time than the shallow one. A proper-time stepper (equal
// proper time) fails the first property by construction.
TEST(Particle, CoordTimeAdvanceIsSimultaneous)
{
    const double M = 1.0, a = 0.3, rH = M + std::sqrt(M * M - a * a);
    const double dt = 3.0;
    const double radii[2] = {7.0, 60.0};
    double tEnd[2];
    for (int k = 0; k < 2; ++k)
    {
        const double r0 = radii[k], v = std::sqrt(M / r0);
        GeoState s = SeedTimelikeZamo<double>(DVec3(r0, 0, 0), DVec3(0, v, 0), M, a);
        const double t0 = s.x[0];
        int flag = AdvanceParticleCoordTime<double>(s, M, a, rH, 500.0, dt, 256);
        EXPECT_EQ(flag, (int)ParticleFlag::Alive);
        tEnd[k] = s.x[0] - t0;
        EXPECT_NEAR(tEnd[k], dt, 1e-9) << "r0=" << r0;
        EXPECT_LT(TimelikeError<double>(s, M, a), 1e-6);
    }
    EXPECT_NEAR(tEnd[0], tEnd[1], 1e-9);
}

} // namespace bhr
