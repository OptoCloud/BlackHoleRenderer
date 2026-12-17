// WeakFieldReference.h - the double precision reference for the far-field shortcut tests: the
// direction at infinity of the past-directed ray (as the renderer traces from a camera) leaving x0
// with the coordinate velocity d. The adaptive integrator of Source/Physics/Geodesic.cpp runs to a
// sphere 40 times the start (at least 2e4 M), then the first-order Schwarzschild tail that remains
// is added (the correction the GPU integrator applies at its escape sphere).
#pragma once

#include "Physics/Geodesic.h"
#include "Physics/KerrSchild.h"

#include <algorithm>
#include <cmath>

namespace bhr::test {

struct WeakFieldReferenceResult
{
    DVec3 dir;
    bool escaped = false;
};

inline WeakFieldReferenceResult WeakFieldReferenceDirection(double M, double a, const DVec3& x0,
                                                            const DVec3& d)
{
    using namespace bhr::physics;
    const TMat4<double> g = Metric<double>(x0, M, a);
    double A = g[0][0], B = 0.0, C = 0.0;
    for (int i = 1; i < 4; ++i)
    {
        B += 2.0 * g[0][i] * d[i - 1];
        for (int j = 1; j < 4; ++j) C += g[i][j] * d[i - 1] * d[j - 1];
    }
    const double disc = std::sqrt(B * B - 4.0 * A * C);
    const double tdot = std::min((-B + disc) / (2.0 * A), (-B - disc) / (2.0 * A));   // past-directed
    const TVec4<double> p = Lower<double>(g, TVec4<double>(tdot, d.x, d.y, d.z));
    IntegratorConfig cfg;
    cfg.rEscape = std::max(2.0e4, 40.0 * glm::length(x0));
    cfg.maxSteps = 400000;
    cfg.relTol = 1e-11;
    cfg.absTol = 1e-13;
    cfg.nullTol = 1e-9;
    const IntegrationResult res = Integrate(MakeState(x0, p), M, a, cfg);
    const TVec4<double> v = Raise<double>(InverseMetric<double>(PosOf(res.state), M, a), res.state.p);
    DVec3 dir(v[1], v[2], v[3]);
    dir /= glm::length(dir);
    const DVec3 pos = PosOf(res.state);
    const double r = glm::length(pos);
    const DVec3 nr = pos / r;
    const double psi = std::acos(std::clamp(glm::dot(dir, nr), -1.0, 1.0));
    const double delta = (M / r) * (2.0 * std::tan(0.5 * psi) - std::sin(psi) * std::cos(psi));
    const DVec3 perp = -nr - glm::dot(-nr, dir) * dir;
    const double pl = glm::length(perp);
    if (pl > 1e-300) dir = dir * std::cos(delta) + perp / pl * std::sin(delta);
    return {dir, res.outcome == Outcome::Escaped};
}

inline double AngleBetween(const DVec3& u, const DVec3& v)
{
    return std::atan2(glm::length(glm::cross(u, v)), glm::dot(u, v));
}

} // namespace bhr::test
