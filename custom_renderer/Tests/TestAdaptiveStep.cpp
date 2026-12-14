// Validation of the adaptive fixed-RK4 march (Physics/Geodesic.h:AdaptiveStepSize
// + RK4StepK1 + the hybrid null guard) used by the GPU/CPU trace.
//
// The fast march must (a) preserve the null constraint and (b) land an escaping
// ray on the SAME asymptotic exit direction as the trusted FP64 Dormand-Prince
// reference integrator — at a sane step count. This pins the adaptive blend's
// accuracy so its constants can be tuned without silently degrading lensing.

#include <gtest/gtest.h>

#include "Physics/Geodesic.h"
#include "Physics/KerrSchild.h"
#include "Utils/Math.h"

#include <cmath>

namespace bhr {

using namespace bhr::physics;

namespace {

GeoState SeedNull(const DVec3& pos, const DVec3& dir, double M, double a)
{
    DVec4 p(0.0, dir.x, dir.y, dir.z);
    p[0] = SolvePt(InverseMetric(pos, M, a), p, 0.0);
    return MakeState(pos, p);
}

DVec3 SpatialDirOf(const GeoState& s, double M, double a)
{
    GeoState d = Rhs(s, M, a);
    DVec3 v(d.x[1], d.x[2], d.x[3]);
    return glm::normalize(v);
}

// March with the adaptive blend exactly as TracePixel does (minus colour/disk).
// Returns the escape direction; reports the step count and worst null error.
struct MarchOut { DVec3 exitDir; int steps; double maxNull; int outcome; };

MarchOut AdaptiveMarch(GeoState s, double M, double a, double rEscape, int maxSteps)
{
    const double rPlus  = M + std::sqrt(std::max(0.0, M * M - a * a));
    const double absorb = rPlus * 1.001;
    const double rEsc2  = rEscape * rEscape;

    MarchOut o; o.exitDir = SpatialDirOf(s, M, a); o.steps = 0; o.maxNull = 0.0; o.outcome = 3;
    for (int i = 0; i < maxSteps; ++i)
    {
        const DVec3 pos = PosOf(s);
        double r = KerrRadius<double>(pos, a);
        if (r <= absorb) { o.outcome = 0; o.steps = i; break; }
        double rho2 = pos.x*pos.x + pos.y*pos.y + pos.z*pos.z;
        if (rho2 > rEsc2) { o.exitDir = SpatialDirOf(s, M, a); o.outcome = 1; o.steps = i; break; }

        GeoState k1 = Rhs(s, M, a);
        double h = AdaptiveStepSize<double>(s, k1, M, r, rPlus);
        GeoState cand = RK4StepK1(s, M, a, h, k1);
        for (int g = 0; g < 3 && NullError(cand, M, a) > 1e-3; ++g)
        {
            h = std::max(h * 0.5, 0.02 * M);
            cand = RK4StepK1(s, M, a, h, k1);
        }
        s = cand;
        o.maxNull = std::max(o.maxNull, NullError(s, M, a));
        o.steps = i + 1;
    }
    return o;
}

double AngleBetween(const DVec3& a, const DVec3& b)
{
    double c = glm::clamp(glm::dot(a, b), -1.0, 1.0);
    return std::acos(c);
}

} // namespace

// --- Deflection matches the FP64 reference --------------------------------
TEST(AdaptiveStep, DeflectionMatchesReference)
{
    IntegratorConfig cfg;
    cfg.relTol = 1e-10; cfg.absTol = 1e-13; cfg.rEscape = 400.0; cfg.maxSteps = 400000;

    struct Case { double a, b; };
    for (Case c : { Case{0.0, 7.0}, Case{0.0, 12.0}, Case{0.0, 25.0},
                    Case{0.9, 7.0}, Case{0.9, 12.0}, Case{0.9, -8.0},
                    Case{0.5, 10.0} })
    {
        GeoState s = SeedNull(DVec3(-80.0, c.b, 0.0), glm::normalize(DVec3(1, 0, 0)), 1.0, c.a);

        IntegrationResult ref = Integrate(s, 1.0, c.a, cfg);
        ASSERT_EQ(ref.outcome, Outcome::Escaped) << "a=" << c.a << " b=" << c.b;
        DVec3 refDir = SpatialDirOf(ref.state, 1.0, c.a);

        MarchOut m = AdaptiveMarch(s, 1.0, c.a, 400.0, 200000);
        ASSERT_EQ(m.outcome, 1) << "a=" << c.a << " b=" << c.b;

        double err = AngleBetween(m.exitDir, refDir);
        // The fast march is a low-order fixed-RK4 blend, not the FP64 oracle; a
        // few milliradians of exit-angle error is acceptable for the live image.
        EXPECT_LT(err, 3e-3) << "a=" << c.a << " b=" << c.b << " err(rad)=" << err;
        EXPECT_LT(m.maxNull, 5e-3) << "a=" << c.a << " b=" << c.b;
        EXPECT_LT(m.steps, 4000)   << "a=" << c.a << " b=" << c.b << " steps=" << m.steps;
    }
}

// --- Null constraint stays bounded on a strongly-lensed ray ---------------
TEST(AdaptiveStep, NullConstraintBoundedStrongField)
{
    // b just above the Schwarzschild critical curve: many photon-orbit windings.
    GeoState s = SeedNull(DVec3(-80.0, 5.25, 0.0), glm::normalize(DVec3(1, 0, 0)), 1.0, 0.0);
    MarchOut m = AdaptiveMarch(s, 1.0, 0.0, 400.0, 200000);
    EXPECT_LT(m.maxNull, 5e-3);
}

} // namespace bhr
