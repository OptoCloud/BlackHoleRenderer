#pragma once

// Tests/ShipOrbitReference.h - independent references for the ship's orbits: the constants of
// motion of a Kerr geodesic from a Kerr-Schild Cartesian state, initial states of known orbits,
// and the exact Schwarzschild periapsis advance. Used by TestShip.cpp, TestFlightModel.cpp and
// TestShipState.cpp.

#include "Physics/Geodesic.h"
#include "Physics/KerrSchild.h"
#include "Physics/Ship.h"
#include "Utils/Math.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace bhr::test {

// E = -p_t, L_z = x p_y - y p_x, H = 1/2 g^{mu nu} p_mu p_nu (-1/2 on the mass shell) and the
// Carter constant Q = p_theta^2 + cos^2(theta) (a^2 (1 - E^2) + L_z^2 / sin^2(theta)). p_theta is
// read from the Cartesian state through the spheroidal angle of the Kerr-Schild chart,
// x + i y = (r - i a) e^{i phi} sin(theta), z = r cos(theta): dx/dtheta = x cot(theta),
// dy/dtheta = y cot(theta), dz/dtheta = -r sin(theta). (The Boyer-Lindquist chart differs only by
// functions of r in t and phi, so p_theta and Q are the same there.)
struct OrbitConsts
{
    double E = 0.0, Lz = 0.0, Q = 0.0, H = 0.0;
};

inline OrbitConsts OrbitConstsOf(const DVec3& x, const DVec4& p, double M, double a)
{
    OrbitConsts c;
    c.E  = -p[0];
    c.Lz = x.x * p[2] - x.y * p[1];
    c.H  = 0.5 * physics::Dot<double>(physics::InverseMetric<double>(x, M, a), p, p);
    const double r   = physics::KerrRadius<double>(x, a);
    const double ct  = x.z / r;
    const double st2 = std::max(1.0 - ct * ct, 1e-300);
    const double st  = std::sqrt(st2);
    const double pth = (p[1] * x.x + p[2] * x.y) * ct / st - p[3] * r * st;
    c.Q = pth * pth + ct * ct * (a * a * (1.0 - c.E * c.E) + c.Lz * c.Lz / st2);
    return c;
}

// Round-off bound for L_z after `steps` integrator steps: each step adds a rounding error of a
// few eps, independent from step to step, so they add up like a random walk: 4 eps sqrt(steps).
inline double LzRoundOff(std::int64_t steps)
{
    return 4.0 * std::numeric_limits<double>::epsilon() * std::sqrt(static_cast<double>(std::max<std::int64_t>(steps, 1)));
}

// dr/dtau of the ship (sign tells approaching or receding), through dr/dx^i of the Kerr radius.
inline double RadialRate(const DVec3& x, const DVec4& p, double M, double a)
{
    const DVec4 u = physics::ShipFourVelocity(x, p, M, a);
    const double r = physics::KerrRadius<double>(x, a);
    const double D = r * (2.0 * r * r - glm::dot(x, x) + a * a);
    return (r * r * (x.x * u[1] + x.y * u[2]) + (r * r + a * a) * x.z * u[3]) / D;
}

// Prograde circular equatorial orbit at Boyer-Lindquist radius r: Omega = sqrt(M) /
// (r^(3/2) + a sqrt(M)) (Bardeen, Press and Teukolsky 1972). The Kerr-Schild chart has the same
// Omega (the charts differ by functions of r in t and phi) and the cylindrical radius
// sqrt(r^2 + a^2) in the equatorial plane. Returns p_mu; x is the start on +x.
inline DVec4 CircularOrbit(double r, double M, double a, DVec3& x)
{
    const double om = std::sqrt(M) / (r * std::sqrt(r) + a * std::sqrt(M));
    x = DVec3(std::sqrt(r * r + a * a), 0.0, 0.0);
    const DVec4 w(1.0, -om * x.y, om * x.x, 0.0);
    const double ut = 1.0 / std::sqrt(-physics::Dot<double>(physics::Metric<double>(x, M, a), w, w));
    return physics::ShipSeed(x, DVec3(w[1], w[2], w[3]) * ut, M, a);
}

// Schwarzschild orbit of semi-latus rectum P (in M) and eccentricity e, started at apoapsis
// r_a = P M / (1 - e) on +x with L = P M / sqrt(P - 3 - e^2) (Cutler, Kennefick and Poisson
// 1994), its plane tilted by `incl` about the x axis. With a != 0 the same start is simply some
// bound, generic orbit of the Kerr hole.
inline DVec4 EccentricOrbit(double P, double e, double M, double a, double incl, DVec3& x)
{
    const double ra = P * M / (1.0 - e);
    const double L  = P * M / std::sqrt(P - 3.0 - e * e);
    x = DVec3(ra, 0.0, 0.0);
    return physics::ShipSeed(x, (L / ra) * DVec3(0.0, std::cos(incl), std::sin(incl)), M, a);
}

// Complete elliptic integral of the first kind K(m), m = k^2, by the arithmetic-geometric mean.
inline double EllipticK(double m)
{
    double A = 1.0, B = std::sqrt(1.0 - m);
    for (int i = 0; i < 40 && A != B; ++i)
    {
        const double t = 0.5 * (A + B);
        B = std::sqrt(A * B);
        A = t;
    }
    return PI / (2.0 * A);
}

// Exact Schwarzschild periapsis advance per radial period (Cutler, Kennefick and Poisson 1994):
// 4 sqrt(P / (P - 6 + 2 e)) K(4 e / (P - 6 + 2 e)) - 2 pi. To first order 6 pi / P, the
// textbook 6 pi M / (a (1 - e^2)).
inline double SchwarzschildPeriapsisAdvance(double P, double e)
{
    const double d = P - 6.0 + 2.0 * e;
    return 4.0 * std::sqrt(P / d) * EllipticK(4.0 * e / d) - 2.0 * PI;
}

} // namespace bhr::test
