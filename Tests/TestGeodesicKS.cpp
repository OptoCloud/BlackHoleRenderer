// Validation of the Kerr-Schild geodesic integrator.
//
// Gates exercised here:
//   * Flat space: rays are straight lines.
//   * |H| (null constraint) stays ~ 0 along an integrated ray.
//   * Conserved E = -p_t and L_z = x p_y - y p_x are stable.
//   * Schwarzschild critical impact parameter b_c = 3 sqrt(3) M ~ 5.196.

#include <gtest/gtest.h>

#include "Physics/Geodesic.h"
#include "Physics/KerrSchild.h"
#include "Utils/Math.h"

#include <cmath>

namespace bhr {

using namespace bhr::physics;

namespace {

// Seed a past-directed null ray at `pos` with flat-space spatial direction
// `dir` (unit). Sets covariant spatial momentum p_i = dir_i, then solves
// H = 0 for p_t, taking the root with p_t < 0 (E = -p_t > 0).
GeoState SeedNull(const DVec3& pos, const DVec3& dir, double M, double a)
{
    DVec4 p(0.0, dir.x, dir.y, dir.z);
    p[0] = SolvePt(InverseMetric(pos, M, a), p, 0.0);
    return MakeState(pos, p);
}

} // namespace

// --- Flat space: straight lines -------------------------------------------

TEST(GeodesicKS, FlatSpaceRaysAreStraight)
{
    GeoState s = SeedNull(DVec3(-50.0, 2.0, -1.0), glm::normalize(DVec3(1, 0, 0)),
                          0.0, 0.0);
    // H must be ~0 at seed.
    EXPECT_NEAR(Hamiltonian(s, 0.0, 0.0), 0.0, 1e-12);

    IntegratorConfig cfg;
    cfg.rEscape = 100.0;
    IntegrationResult res = Integrate(s, 0.0, 0.0, cfg);
    ASSERT_EQ(res.outcome, Outcome::Escaped);

    // With M=0 the momentum is unchanged (no curvature) and the path is exactly
    // straight: max angular deviation < 1e-6 over the run (section 13).
    DVec3 p0(s.p[1], s.p[2], s.p[3]);
    DVec3 pf(res.state.p[1], res.state.p[2], res.state.p[3]);
    double cosAng = glm::dot(glm::normalize(p0), glm::normalize(pf));
    EXPECT_GT(cosAng, 1.0 - 1e-12);
    EXPECT_LT(res.maxNull, 1e-10);
}

// --- Null constraint preserved through the strong field -------------------

TEST(GeodesicKS, NullConstraintPreservedSchwarzschild)
{
    GeoState s = SeedNull(DVec3(-30.0, 8.0, 0.0), glm::normalize(DVec3(1, 0, 0)),
                          1.0, 0.0);
    IntegratorConfig cfg;
    cfg.rEscape = 200.0;
    IntegrationResult res = Integrate(s, 1.0, 0.0, cfg);
    // This impact parameter (b=8 > b_c) escapes after deflection.
    EXPECT_EQ(res.outcome, Outcome::Escaped);
    EXPECT_LT(res.maxNull, 1e-7);   // section 4.2 final-mode bound
}

// --- Conserved quantities (section 12) ------------------------------------

TEST(GeodesicKS, EnergyAndAngularMomentumConserved)
{
    GeoState s = SeedNull(DVec3(-40.0, 6.0, 0.0), glm::normalize(DVec3(1, 0, 0)),
                          1.0, 0.9);
    double E0  = EnergyOf(s);
    double Lz0 = AngMomZOf(s);

    IntegratorConfig cfg;
    cfg.rEscape = 200.0;
    IntegrationResult res = Integrate(s, 1.0, 0.9, cfg);

    // p_t is held fixed by the RHS (d_t g = 0) so E is conserved to ~machine.
    EXPECT_NEAR(EnergyOf(res.state), E0, 1e-9);
    // L_z drift is pure integrator error; expect it tiny.
    EXPECT_NEAR(AngMomZOf(res.state), Lz0, 1e-6 * std::max(1.0, std::abs(Lz0)));
}

// --- Schwarzschild critical impact parameter b_c = 3 sqrt(3) M ------------

TEST(GeodesicKS, SchwarzschildCriticalImpactParameter)
{
    const double M = 1.0, a = 0.0;
    const double x0 = -80.0;   // start well outside, moving +x

    IntegratorConfig cfg;
    cfg.relTol   = 1e-8;
    cfg.absTol   = 1e-11;
    cfg.rEscape  = 250.0;
    cfg.maxSteps = 60000;

    // captured(b): true if a ray at offset y=b falls in. The exact separatrix
    // criterion is whether the closest approach crosses the photon sphere
    // r = 3M: rays with b > b_c turn around at r_turn > 3M, rays with b < b_c
    // plunge. This is robust even for near-critical rays that linger at the
    // photon orbit and exhaust the step budget (their r_min is already settled).
    auto captured = [&](double b) {
        GeoState s = SeedNull(DVec3(x0, b, 0.0), glm::normalize(DVec3(1, 0, 0)), M, a);
        IntegrationResult r = Integrate(s, M, a, cfg);
        return r.rMin < 3.0 * M;
    };

    double lo = 3.0, hi = 8.0;   // lo (offset) captures, hi escapes
    ASSERT_TRUE(captured(lo));
    ASSERT_FALSE(captured(hi));
    for (int i = 0; i < 28; ++i)
    {
        double mid = 0.5 * (lo + hi);
        if (captured(mid)) lo = mid; else hi = mid;
    }
    // The critical *impact parameter* is b = |L_z| / E, computed from the
    // conserved quantities of the separatrix ray - not the geometric y-offset,
    // which carries an O(M/r_o) frame correction at finite observer radius.
    double yStar = 0.5 * (lo + hi);
    GeoState sc = SeedNull(DVec3(x0, yStar, 0.0), glm::normalize(DVec3(1, 0, 0)), M, a);
    double bc = std::abs(AngMomZOf(sc)) / EnergyOf(sc);
    EXPECT_NEAR(bc, 3.0 * std::sqrt(3.0), 0.02);   // 5.19615...
}

} // namespace bhr
