// Validation of the Kerr-Schild metric reference.
//
// The derivative-vs-finite-difference test is the debug oracle (section 3): it
// guards the single highest-risk piece of the project, the analytic d_mu g^{ab}.

#include <gtest/gtest.h>

#include "Physics/KerrSchild.h"
#include "Utils/Math.h"

#include <cmath>

namespace bhr {

using namespace bhr::physics;

namespace {

// eta^{mu nu} l_mu l_nu  — must vanish (l is null wrt the flat metric).
double EtaNull(const DVec4& l)
{
    return -l[0] * l[0] + l[1] * l[1] + l[2] * l[2] + l[3] * l[3];
}

double MaxAbsDiff(const DMat4& A, const DMat4& B)
{
    double m = 0.0;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            m = std::max(m, std::abs(A[i][j] - B[i][j]));
    return m;
}

} // namespace

// --- Implicit Kerr radius -------------------------------------------------

TEST(KerrSchild, RadiusReducesToEuclideanForSchwarzschild)
{
    // a = 0  =>  r = |pos|.
    DVec3 p(3.0, 4.0, 12.0);   // |p| = 13
    EXPECT_NEAR(KerrRadius(p, 0.0), 13.0, 1e-12);
}

TEST(KerrSchild, RadiusOnSpinAxisEqualsZ)
{
    // On the +z axis (x=y=0): r = |z| for any spin.
    EXPECT_NEAR(KerrRadius(DVec3(0.0, 0.0, 7.0), 0.9), 7.0, 1e-12);
}

TEST(KerrSchild, RadiusEquatorialRing)
{
    // z = 0, rho^2 > a^2  =>  r = sqrt(x^2 + y^2 - a^2).
    double a = 0.8;
    DVec3 p(5.0, 0.0, 0.0);
    EXPECT_NEAR(KerrRadius(p, a), std::sqrt(25.0 - a * a), 1e-12);
}

// --- Null vector ----------------------------------------------------------

TEST(KerrSchild, PrincipalNullVectorIsNull)
{
    for (double a : {0.0, 0.5, 0.998})
    {
        KSData d = EvalKS(DVec3(6.0, -2.0, 3.0), 1.0, a);
        EXPECT_NEAR(EtaNull(d.l_dn), 0.0, 1e-12) << "a=" << a;
    }
}

// --- Inverse metric is the true inverse -----------------------------------

TEST(KerrSchild, InverseMetricInvertsMetric)
{
    DVec3 p(6.0, -2.0, 3.0);
    DMat4 g    = Metric(p, 1.0, 0.9);
    DMat4 ginv = InverseMetric(p, 1.0, 0.9);

    // g_{mu alpha} g^{alpha nu} = delta^nu_mu.
    for (int mu = 0; mu < 4; ++mu)
        for (int nu = 0; nu < 4; ++nu)
        {
            double s = 0.0;
            for (int al = 0; al < 4; ++al) s += g[mu][al] * ginv[al][nu];
            EXPECT_NEAR(s, (mu == nu) ? 1.0 : 0.0, 1e-10)
                << "mu=" << mu << " nu=" << nu;
        }
}

TEST(KerrSchild, MetricApproachesMinkowskiFarAway)
{
    DMat4 g = InverseMetric(DVec3(1000.0, 0.0, 0.0), 1.0, 0.9);
    DMat4 eta(0.0); eta[0][0] = -1; eta[1][1] = 1; eta[2][2] = 1; eta[3][3] = 1;
    EXPECT_LT(MaxAbsDiff(g, eta), 1e-2);
}

// --- THE ORACLE: analytic d_mu g^{ab} vs central finite differences -------

TEST(KerrSchild, AnalyticDerivativesMatchFiniteDifference)
{
    // Random-ish probe points well outside the horizon, a range of spins.
    const DVec3 pts[] = {
        {6.0, -2.0, 3.0}, {10.0, 4.0, -5.0}, {4.0, 0.0, 0.0},
        {3.0, 3.0, 3.0},  {-7.0, 2.0, 1.0},  {5.0, -5.0, 8.0},
    };
    for (double a : {0.0, 0.3, 0.7, 0.95})
        for (const DVec3& p : pts)
        {
            MetricDerivs an = InverseMetricDerivs(p, 1.0, a);
            MetricDerivs fd = InverseMetricDerivsFD(p, 1.0, a, 1e-5);
            for (int mu = 1; mu <= 3; ++mu)
            {
                double diff = MaxAbsDiff(an.d[mu], fd.d[mu]);
                EXPECT_LT(diff, 1e-6)
                    << "a=" << a << " mu=" << mu
                    << " at (" << p.x << "," << p.y << "," << p.z << ")";
            }
            // d/dt is identically zero (stationary spacetime).
            EXPECT_EQ(an.d[0][0][0], 0.0);
        }
}

} // namespace bhr

// KerrRadius inside the ring radius (rho < |a|): the textbook form 0.5 (A + sqrt(A^2 + 4 a^2 z^2))
// cancels there. Checked against a long-double evaluation of the same root.
TEST(KerrSchild, KerrRadiusStableInsideRing)
{
    const double a = 0.9;
    for (double z : {1e-3, 1e-5, 1e-7})
    {
        const bhr::DVec3 p(0.3, 0.2, z);
        const long double rho2 = 0.3L * 0.3L + 0.2L * 0.2L + (long double) z * z;
        const long double A    = rho2 - (long double) a * a;
        const long double S    = std::sqrt(A * A + 4.0L * a * a * z * z);
        const long double ref  = std::sqrt(2.0L * a * a * z * z / (S - A));
        const double r = bhr::physics::KerrRadius<double>(p, a);
        EXPECT_NEAR(r / static_cast<double>(ref), 1.0, 1e-12) << "z = " << z;
        // r z-symmetric identity: x^2+y^2 = (r^2+a^2)(1 - z^2/r^2)
        const double lhs = 0.3 * 0.3 + 0.2 * 0.2, rhs = (r * r + a * a) * (1.0 - z * z / (r * r));
        EXPECT_NEAR(lhs, rhs, 1e-12);
    }
}
