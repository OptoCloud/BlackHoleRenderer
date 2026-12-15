// Validation of the observer tetrad and camera ray generation
// (tetrad rays stay straight).

#include <gtest/gtest.h>

#include "Physics/Tetrad.h"
#include "Physics/Geodesic.h"
#include "Physics/KerrSchild.h"
#include "Utils/Math.h"

#include <cmath>

namespace bhr {

using namespace bhr::physics;

namespace {

// Assert g(e_a, e_b) == eta_(a)(b) for the whole tetrad.
void ExpectOrthonormal(const DMat4& g, const std::array<DVec4, 4>& e, double tol)
{
    const double eta[4] = {-1, 1, 1, 1};
    for (int a = 0; a < 4; ++a)
        for (int b = 0; b < 4; ++b)
        {
            double expected = (a == b) ? eta[a] : 0.0;
            EXPECT_NEAR(Dot(g, e[a], e[b]), expected, tol)
                << "a=" << a << " b=" << b;
        }
}

} // namespace

// --- Observer 4-velocities are timelike unit vectors ----------------------

TEST(Tetrad, ZamoIsUnitTimelike)
{
    for (double a : {0.0, 0.6, 0.95})
    {
        DVec3 p(8.0, 0.0, 4.0);
        DMat4 g = Metric(p, 1.0, a);
        DVec4 u = ZamoObserver(p, 1.0, a);
        EXPECT_NEAR(Dot(g, u, u), -1.0, 1e-10) << "a=" << a;
    }
}

TEST(Tetrad, StaticObserverIsUnitTimelikeOutsideErgosphere)
{
    // Well outside the ergosphere (equatorial r=10): static observer valid.
    DVec3 p(10.0, 0.0, 0.0);
    DMat4 g = Metric(p, 1.0, 0.9);
    DVec4 u = StaticObserver(p, 1.0, 0.9);
    EXPECT_NEAR(Dot(g, u, u), -1.0, 1e-10);
    EXPECT_GT(u[0], 0.0);                 // future-directed
    EXPECT_EQ(u[1], 0.0);                 // truly static (no spatial velocity)
}

// --- Tetrad orthonormality (the core section-5.2 contract) ----------------

TEST(Tetrad, ZamoTetradIsOrthonormalKerr)
{
    for (double a : {0.0, 0.5, 0.9})
        for (const DVec3& p : {DVec3(10, 0, 0), DVec3(6, -3, 4), DVec3(0, 0, 12)})
        {
            DMat4 g = Metric(p, 1.0, a);
            auto e = BuildTetrad(g, ZamoObserver(p, 1.0, a));
            ExpectOrthonormal(g, e, 1e-9);
        }
}

// --- Camera rays are null and, in flat space, straight --------------------

TEST(Tetrad, GeneratedRayIsNull)
{
    DVec3 cam(0.0, 2.0, 20.0);
    double M = 1.0, a = 0.7;
    auto e = BuildTetrad(Metric(cam, M, a), ZamoObserver(cam, M, a));
    GeoState s = GenerateCameraRay(cam, e, glm::normalize(DVec3(0.1, -0.2, -1.0)), M, a);
    EXPECT_NEAR(Hamiltonian(s, M, a), 0.0, 1e-10);   // null constraint at seed
}

TEST(Tetrad, FlatSpaceTetradRaysAreStraight)
{
    // M=0: tetrad is the coordinate frame; a generated ray must travel exactly
    // along dHat and escape with unchanged direction (tetrad rays are straight in flat space).
    DVec3 cam(0.0, 0.0, 60.0);
    DVec3 dHat = glm::normalize(DVec3(0.2, 0.1, -1.0));
    auto e = BuildTetrad(Metric(cam, 0.0, 0.0), ZamoObserver(cam, 0.0, 0.0));
    GeoState s = GenerateCameraRay(cam, e, dHat, 0.0, 0.0);

    IntegratorConfig cfg;
    cfg.rEscape = 200.0;
    IntegrationResult res = Integrate(s, 0.0, 0.0, cfg);
    ASSERT_EQ(res.outcome, Outcome::Escaped);

    // Spatial velocity dx^i/dlambda = g^{ij} p_j = p_i (flat) must point along dHat.
    DVec3 vel(res.state.p[1], res.state.p[2], res.state.p[3]);
    double cosAng = glm::dot(glm::normalize(vel), dHat);
    EXPECT_GT(cosAng, 1.0 - 1e-12);
    EXPECT_LT(res.maxNull, 1e-10);
}

} // namespace bhr
