#pragma once

// Physics/Tetrad.h - local observer tetrad and camera ray generation.
//
// Rays MUST be generated from a local orthonormal tetrad e_(a)^mu satisfying
//   g_mu_nu e_(a)^mu e_(b)^nu = eta_(a)(b),
// built by Gram-Schmidt against the metric (coordinate-agnostic, seam-free).
//
// PRECISION: header-only templates on the scalar type T (float preview / double
// final), sharing one source across precisions (see KerrSchild.h).

#include "Physics/Geodesic.h"
#include "Physics/KerrSchild.h"
#include "Utils/GpuQualifiers.h"
#include "Utils/Math.h"

#include <array>
#include <cmath>

namespace bhr::physics {

// Kerr-Schild slice-normal observer (despite the name, NOT the Boyer-Lindquist
// ZAMO): u^mu = -g^{mu t} / sqrt(-g^{tt}), the unit normal of the KS t = const
// slices. It falls inward (not a hovering frame; see Ship.h ShipHoverObserver
// for the BL ZAMO). Valid everywhere, including the ergosphere and inside the
// horizon (g^{tt} = -(1+f) < 0), and seam-free in KS.
template<class T>
BHR_HD inline TVec4<T> ZamoObserver(const TVec3<T>& pos, T M, T a)
{
    TMat4<T> gi = InverseMetric<T>(pos, M, a);
    T gtt = gi[0][0];                  // g^{tt} < 0 outside the horizon
    T inv = T(1) / std::sqrt(-gtt);
    return TVec4<T>(-gi[0][0] * inv, -gi[1][0] * inv,
                    -gi[2][0] * inv, -gi[3][0] * inv);
}

// Static observer: u^mu = (1/sqrt(-g_tt), 0, 0, 0). Valid only OUTSIDE the
// ergosphere (g_tt < 0); returns the slice-normal observer (ZamoObserver) as
// a fallback otherwise.
template<class T>
BHR_HD inline TVec4<T> StaticObserver(const TVec3<T>& pos, T M, T a)
{
    TMat4<T> g = Metric<T>(pos, M, a);
    T gtt = g[0][0];
    if (gtt >= T(0))
        return ZamoObserver<T>(pos, M, a);
    return TVec4<T>(T(1) / std::sqrt(-gtt), T(0), T(0), T(0));
}

// Orthonormal tetrad e[0..3] (contravariant e_(a)^mu) with e[0]=u (timelike)
// and e[1..3] spacelike, built by Gram-Schmidt against g. g(e_a,e_b)=eta_(a)(b).
template<class T>
BHR_HD inline std::array<TVec4<T>, 4> BuildTetrad(const TMat4<T>& g, const TVec4<T>& u)
{
    std::array<TVec4<T>, 4> e;

    // e[0] = u, normalized so <u,u> = -1.
    T uu = Dot<T>(g, u, u);                  // should be < 0 (timelike)
    e[0] = u / std::sqrt(-uu);

    // Spacelike basis: Gram-Schmidt the coordinate axes against the metric.
    const TVec4<T> seeds[3] = {
        TVec4<T>(0, 1, 0, 0), TVec4<T>(0, 0, 1, 0), TVec4<T>(0, 0, 0, 1)
    };
    for (int k = 1; k <= 3; ++k)
    {
        TVec4<T> v = seeds[k - 1];
        // Remove the timelike component: <e0,e0> = -1.
        v -= (Dot<T>(g, v, e[0]) / Dot<T>(g, e[0], e[0])) * e[0];
        // Remove previously built spacelike components: <e_j,e_j> = +1.
        for (int j = 1; j < k; ++j)
            v -= (Dot<T>(g, v, e[j]) / Dot<T>(g, e[j], e[j])) * e[j];
        T n = std::sqrt(Dot<T>(g, v, v));    // spacelike => > 0
        e[k] = v / n;
    }
    return e;
}

// Generate a future-directed reference ray. dHat is a unit direction in the
// camera's local spatial frame (components along e[1], e[2], e[3]). Local null
// momentum has frame components p^(a) = (1, dHat); the returned state carries
// the lowered covariant momentum p_mu and position (t=0, pos).
template<class T>
BHR_HD inline GeoStateT<T> GenerateCameraRay(const TVec3<T>& pos,
                                             const std::array<TVec4<T>, 4>& tetrad,
                                             const TVec3<T>& dHat, T M, T a)
{
    TVec4<T> pUp = tetrad[0] + dHat.x * tetrad[1] + dHat.y * tetrad[2] + dHat.z * tetrad[3];
    return MakeState<T>(pos, Lower<T>(Metric<T>(pos, M, a), pUp));   // p_mu = g_mu_nu p^nu
}

} // namespace bhr::physics
