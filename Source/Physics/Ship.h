#pragma once

// Physics/Ship.h - a piloted unit-mass body (the flight-mode ship).
//
// With gravity the ship is a timelike geodesic of the Kerr-Schild metric between thrusts
// (state: hole-relative position + covariant momentum p_mu, g^{mu nu} p_mu p_nu = -1).
// Without gravity it obeys special relativity in the scene's coordinates (state: the
// proper velocity u = gamma v). In both, thrust is a PROPER acceleration in the ship's
// rest frame, given as the rapidity it adds (acceleration times ship time). Speed
// therefore approaches c and never reaches it; nothing is clamped.

#include "Physics/Geodesic.h"
#include "Physics/KerrSchild.h"
#include "Physics/Tetrad.h"
#include "Utils/Math.h"

#include <algorithm>
#include <cmath>

namespace bhr::physics {

// p_t of the unit-mass, future-directed ship from the spatial part of its momentum.
inline double ShipSolvePt(const DMat4& gi, const DVec4& p) { return SolvePt<double>(gi, p, 1.0); }

// u^mu = g^{mu nu} p_nu at `rel`.
inline DVec4 ShipFourVelocity(const DVec3& rel, const DVec4& p, double M, double a)
{
    return Raise<double>(InverseMetric<double>(rel, M, a), p);
}

// Covariant momentum of a ship whose 4-velocity has the spatial components `uSpatial`.
inline DVec4 ShipSeed(const DVec3& rel, const DVec3& uSpatial, double M, double a)
{
    const DMat4 g  = Metric<double>(rel, M, a);
    const DMat4 gi = InverseMetric<double>(rel, M, a);
    // u^t from g_{mu nu} u^mu u^nu = -1 with the given spatial components. Where d/dt is
    // timelike (outside the ergoregion) the future-directed root is unique. Inside it those
    // components may not belong to any timelike vector (nothing can stand still there):
    // then they are read as the motion seen by the local non-rotating observer instead.
    const double gtt = g[0][0];
    double b = 0.0, c = 1.0;
    for (int i = 1; i < 4; ++i)
    {
        b += g[0][i] * uSpatial[i - 1];
        for (int j = 1; j < 4; ++j) c += g[i][j] * uSpatial[i - 1] * uSpatial[j - 1];
    }
    const double disc = b * b - gtt * c;
    const double ut = (gtt < -1e-9 && disc >= 0.0) ? (-b - std::sqrt(disc)) / gtt : 0.0;
    DVec4 p = Lower<double>(g, DVec4(ut, uSpatial.x, uSpatial.y, uSpatial.z));
    p[0] = ShipSolvePt(gi, p);
    return p;
}

// The hovering observer: fixed radius and latitude, turning with the frame dragging at
// omega = 2 M a r / ((r^2 + a^2)^2 - a^2 Delta sin^2 theta). This is the Boyer-Lindquist
// ZAMO; in Kerr-Schild Cartesian coordinates it is u ~ (1, -omega y, omega x, 0), because
// the two charts differ only by functions of r in t and phi. (Tetrad.h's ZamoObserver is
// the normal of the Kerr-Schild time slices, which falls inward: not a hovering frame.)
// Timelike everywhere outside the horizon.
inline DVec4 ShipHoverObserver(const DVec3& rel, double M, double a)
{
    const double r  = KerrRadius<double>(rel, a);
    const double ct = r > 0.0 ? std::clamp(rel.z / r, -1.0, 1.0) : 0.0;
    const double s2 = 1.0 - ct * ct;
    const double ra = r * r + a * a;
    const double A  = ra * ra - a * a * (r * r - 2.0 * M * r + a * a) * s2;
    const double om = A > 0.0 ? 2.0 * M * a * r / A : 0.0;
    const DVec4 w(1.0, -om * rel.y, om * rel.x, 0.0);
    const DMat4 g = Metric<double>(rel, M, a);
    const double q = Dot<double>(g, w, w);
    return q < 0.0 ? w / std::sqrt(-q) : ZamoObserver<double>(rel, M, a);
}

// Gravity-off ship: proper velocity `mom` (gamma v, scene axes) relative to the Kerr-Schild
// slice-normal observer uN, carried into its rest space by the symmetric isometry the camera
// rays use (TetradKS.hlsl CameraDirNormalKS): u = sqrt(1 + |mom|^2) uN + (0, h^(-1/2) mom),
// h^(-1/2) = I + (1/sqrt(1 + f) - 1) l l^T. Unit timelike at every speed and place, and far
// from the hole it is the special-relativistic gamma (1, v).
inline DVec4 FlatShipFourVelocity(const DVec3& rel, const DVec3& mom, double M, double a)
{
    const KSDataT<double> d = EvalKS<double>(rel, M, a);
    const double sN = std::sqrt(1.0 + d.f);
    const DVec3  l(d.l_up[1], d.l_up[2], d.l_up[3]);
    const DVec4  uN(sN, -d.f * l.x / sN, -d.f * l.y / sN, -d.f * l.z / sN);
    const DVec3  s = mom + (1.0 / sN - 1.0) * glm::dot(l, mom) * l;
    return std::sqrt(1.0 + glm::dot(mom, mom)) * uN + DVec4(0.0, s.x, s.y, s.z);
}

// Speed of a body with 4-velocity u measured by the hovering observer: gamma = -g(u, u_hover).
inline double ShipSpeedOfU(const DVec3& rel, const DVec4& u, double M, double a)
{
    const double gamma = -Dot<double>(Metric<double>(rel, M, a), u, ShipHoverObserver(rel, M, a));
    return gamma > 1.0 ? std::sqrt(1.0 - 1.0 / (gamma * gamma)) : 0.0;
}

inline double ShipLocalSpeed(const DVec3& rel, const DVec4& p, double M, double a)
{
    return ShipSpeedOfU(rel, ShipFourVelocity(rel, p, M, a), M, a);
}

// The ship's frame at a point: both metrics and its 4-velocity, with p put on the mass
// shell first. ShipCommit writes a changed 4-velocity back into the momentum.
struct ShipFrame
{
    DMat4 g, gi;
    DVec4 u;
};

inline ShipFrame ShipFrameAt(DVec4& p, const DVec3& rel, double M, double a)
{
    ShipFrame f;
    f.g  = Metric<double>(rel, M, a);
    f.gi = InverseMetric<double>(rel, M, a);
    p[0] = ShipSolvePt(f.gi, p);
    f.u  = Raise<double>(f.gi, p);
    return f;
}

inline void ShipCommit(DVec4& p, const ShipFrame& f, const DVec4& u)
{
    const DVec4 lowered = Lower<double>(f.g, u);
    p[1] = lowered[1]; p[2] = lowered[2]; p[3] = lowered[3];
    p[0] = ShipSolvePt(f.gi, p);            // exactly on the mass shell again
}

// Thrust along the coordinate direction `dir` (unit), adding rapidity `dw`. The direction is
// projected into the ship's rest space (orthogonal to u) and normalised with the metric.
inline void ShipThrust(DVec4& p, const DVec3& rel, const DVec3& dir, double dw, double M, double a)
{
    const ShipFrame f = ShipFrameAt(p, rel, M, a);
    const DVec4 N(0.0, dir.x, dir.y, dir.z);
    const DVec4 e = N + Dot<double>(f.g, N, f.u) * f.u;         // u.u = -1
    const double n2 = Dot<double>(f.g, e, e);
    if (n2 <= 1e-14)
        return;
    // Exact for a constant proper acceleration over the step: u' = cosh(dw) u + sinh(dw) e.
    ShipCommit(p, f, std::cosh(dw) * f.u + (std::sinh(dw) / std::sqrt(n2)) * e);
}

// The ship's motion relative to the observer z: u = gamma z + sinh(w) s with s unit, in z's rest
// space. s is u - gamma z normalised; that subtraction loses only ~eps relative at any gamma.
inline DVec4 ShipMotionDir(const ShipFrame& f, const DVec4& z, double gamma)
{
    const DVec4 s = f.u - gamma * z;
    return s / std::sqrt(std::max(Dot<double>(f.g, s, s), 1e-300));
}

// Brake toward rest relative to the hovering observer, removing at most rapidity `dw`
// and never overshooting. The boost toward z keeps the direction of motion s and lowers the
// rapidity: u' = cosh(w - dw) z + sinh(w - dw) s. (The same boost written as
// cosh(dw) u + sinh(dw) (z - gamma u)/|..| cancelled gamma^2-sized terms: from gamma ~ 1e3
// it lost its digits, and at 1e12 the momentum overflowed.)
inline void ShipBrake(DVec4& p, const DVec3& rel, double dw, double M, double a)
{
    const ShipFrame f = ShipFrameAt(p, rel, M, a);
    const DVec4 z = ShipHoverObserver(rel, M, a);
    const double gamma = -Dot<double>(f.g, f.u, z);
    const double w = gamma > 1.0 ? std::acosh(gamma) : 0.0;     // rapidity relative to the observer
    if (w <= dw)
    {
        ShipCommit(p, f, z);
        return;
    }
    ShipCommit(p, f, std::cosh(w - dw) * z + std::sinh(w - dw) * ShipMotionDir(f, z, gamma));
}

// Hold the Lorentz factor relative to the hovering observer at `maxGamma`, keeping the
// direction of motion. Returns true when it limited the speed.
inline bool ShipLimitGamma(DVec4& p, const DVec3& rel, double maxGamma, double M, double a)
{
    DVec4 q = p;                                                // p is left alone when under the limit
    const ShipFrame f = ShipFrameAt(q, rel, M, a);
    const DVec4 z = ShipHoverObserver(rel, M, a);
    const double gamma = -Dot<double>(f.g, f.u, z);
    if (!(gamma > maxGamma))
        return false;
    ShipCommit(q, f, maxGamma * z + std::sqrt((maxGamma - 1.0) * (maxGamma + 1.0)) * ShipMotionDir(f, z, gamma));
    p = q;
    return true;
}

struct ShipAdvanceResult
{
    bool   captured = false;    // reached stopFactor * r+
    double tau      = 0.0;      // proper time actually flown
};

// Coast for `dTau` of ship time along the geodesic. Substeps are the photon tracer's
// adaptive step, clipped so the total is exactly dTau. The momentum is put back on the
// mass shell first, which also removes integrator drift from earlier calls.
inline ShipAdvanceResult ShipAdvance(DVec3& rel, DVec4& p, double dTau, double M, double a,
                                     double stopFactor = 1.02, int maxSub = 512)
{
    ShipAdvanceResult out;
    p[0] = ShipSolvePt(InverseMetric<double>(rel, M, a), p);
    GeoState s = MakeState<double>(rel, p);
    const double rH = OuterHorizon<double>(M, a);
    double left = dTau;
    for (int i = 0; i < maxSub && left > 0.0; ++i)
    {
        const GeoState k1 = Rhs<double>(s, M, a);
        const double r = KerrRadius<double>(PosOf<double>(s), a);
        if (r <= rH * stopFactor) { out.captured = true; break; }
        double h = AdaptiveStepSize<double>(s, k1, M, r, rH);
        // Fast and deep, the photon step is too coarse in ship time: also keep each substep's
        // coordinate move under 1 % of the radius.
        const double sp = std::sqrt(k1.x[1] * k1.x[1] + k1.x[2] * k1.x[2] + k1.x[3] * k1.x[3]);
        if (sp > 0.0) h = std::min(h, 0.01 * r / sp);
        h = std::min(h, left);
        if (!(h > 0.0)) break;
        s = RK4StepK1<double>(s, M, a, h, k1);
        left -= h;
    }
    rel = PosOf<double>(s);
    p   = s.p;
    out.tau = dTau - left;
    return out;
}

// ---- No gravity: special relativity. u is the proper velocity gamma v. ----

// Thrust along `dir` (unit, in the ship's rest frame) adding rapidity `dw`.
inline DVec3 FlatThrust(const DVec3& u, const DVec3& dir, double dw)
{
    // 4-velocity U = (gamma, u); the thrust direction boosted to the scene frame is
    // E = (u.n, n + (gamma - 1)(vhat.n) vhat); U' = cosh(dw) U + sinh(dw) E.
    const double usp = std::sqrt(u.x * u.x + u.y * u.y + u.z * u.z);
    DVec3 e = dir;
    if (usp > 1e-12)
    {
        const DVec3 vhat = u / usp;
        e += (std::sqrt(1.0 + usp * usp) - 1.0) * (vhat.x * dir.x + vhat.y * dir.y + vhat.z * dir.z) * vhat;
    }
    return std::cosh(dw) * u + std::sinh(dw) * e;
}

// Brake: thrust against the motion, never past rest.
inline DVec3 FlatBrake(const DVec3& u, double dw)
{
    const double usp = std::sqrt(u.x * u.x + u.y * u.y + u.z * u.z);
    const double w = std::asinh(usp) - dw;
    return (usp > 0.0 && w > 0.0) ? u * (std::sinh(w) / usp) : DVec3(0.0);
}

} // namespace bhr::physics
