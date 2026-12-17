#pragma once

// Physics/Particle.h - massive-particle (timelike geodesic) initial conditions
// and integration, built on the SAME Kerr-Schild geodesic machinery as the null
// photon trace (Geodesic.h). The geodesic equation is identical for massive and
// massless test particles; only two things change for a unit-rest-mass particle:
//   * normalization: g^{mu nu} p_mu p_nu = -1   (vs 0 for a photon),
//     i.e. H = 1/2 g p p = -1/2 instead of 0.
//   * the affine parameter lambda IS proper time tau.
//
// IMPORTANT: the adaptive RK45 Integrate()/DP45Step() in Geodesic.h is UNUSABLE
// for massive particles - its step rejection gates on the null error |H|/p_t^2 <
// nullTol, which a timelike H = -1/2 violates every step. Massive particles use
// the null-AGNOSTIC forward path (AdaptiveStepSize + RK4StepK1), which is exactly
// the integrator the GPU photon trace already uses (it never looks at H).
//
// Header-only and templated on the scalar type T, BHR_HD, so the same source runs
// on the CPU particle backend and the CUDA particle kernel
// (Source/ParticleBackend/CpuParticleBackend.cpp, CudaParticleBackend.cu).

#include "Physics/Geodesic.h"
#include "Physics/KerrSchild.h"
#include "Physics/Tetrad.h"
#include "Utils/GpuQualifiers.h"
#include "Utils/Math.h"

#include <array>
#include <cmath>

namespace bhr::physics {

// Timelike-normalization error |g^{mu nu} p_mu p_nu + 1| = |2H + 1|. For a
// unit-mass timelike geodesic this stays ~0 along the path (analog of NullError).
template<class T>
BHR_HD inline T TimelikeError(const GeoStateT<T>& s, T M, T a)
{
    return std::abs(T(2) * Hamiltonian<T>(s, M, a) + T(1));
}

// Seed a massive particle at `pos` with local 3-velocity `beta` (|beta| < 1)
// expressed in the spatial frame of `tetrad` (e[1],e[2],e[3]). The 4-velocity
//   u^mu = gamma (e0 + beta_i e_i),  gamma = 1/sqrt(1-|beta|^2)
// is timelike-normalized to <u,u> = -1 by construction (orthonormal tetrad); the
// returned state carries the lowered covariant momentum p_mu = u_mu (m = 1) and
// position (t = 0, pos). beta = 0 => particle at rest in the observer's frame.
template<class T>
BHR_HD inline GeoStateT<T> SeedTimelike(const TVec3<T>& pos,
                                        const std::array<TVec4<T>, 4>& tetrad,
                                        const TVec3<T>& beta, T M, T a)
{
    T b2 = beta.x * beta.x + beta.y * beta.y + beta.z * beta.z;
    if (b2 > T(0.999999)) b2 = T(0.999999);     // clamp below the light cone
    T gamma = T(1) / std::sqrt(T(1) - b2);

    TVec4<T> uUp = gamma * (tetrad[0] + beta.x * tetrad[1]
                                      + beta.y * tetrad[2]
                                      + beta.z * tetrad[3]);

    return MakeState<T>(pos, Lower<T>(Metric<T>(pos, M, a), uUp));   // p_mu = g_mu_nu u^nu
}

// Convenience: seed using the Kerr-Schild slice-normal observer's tetrad at
// `pos` (ZamoObserver; despite the name it is not the Boyer-Lindquist ZAMO).
// It is valid everywhere, incl. the ergosphere, so beta is the particle
// velocity relative to that infalling slice-normal frame.
template<class T>
BHR_HD inline GeoStateT<T> SeedTimelikeZamo(const TVec3<T>& pos, const TVec3<T>& beta, T M, T a)
{
    TMat4<T> g = Metric<T>(pos, M, a);
    TVec4<T> u = ZamoObserver<T>(pos, M, a);
    std::array<TVec4<T>, 4> tet = BuildTetrad<T>(g, u);
    return SeedTimelike<T>(pos, tet, beta, M, a);
}

// One adaptive FORWARD step of a massive particle along proper time (null-agnostic
// path: AdaptiveStepSize picks a step that bounds curvature / speed / horizon
// proximity, then a single RK4 step is taken - no reject/retry). `rHorizon` =
// OuterHorizon(M,a).
// If `hOut` is non-null it receives the proper-time step taken.
template<class T>
BHR_HD inline GeoStateT<T> StepParticle(const GeoStateT<T>& s, T M, T a, T rHorizon, T* hOut = nullptr)
{
    GeoStateT<T> k1 = Rhs<T>(s, M, a);
    T r = KerrRadius<T>(PosOf<T>(s), a);
    T h = AdaptiveStepSize<T>(s, k1, M, r, rHorizon);
    if (hOut) *hOut = h;
    return RK4StepK1<T>(s, M, a, h, k1);
}

// Particle-step outcome flag (shared by the CPU and CUDA particle backends).
enum class ParticleFlag : int { Alive = 0, Captured = 1, Escaped = 2 };

// Advance ONE particle by exactly `dt` of COORDINATE time (the clock all particles
// share), using adaptive substeps whose last one is clipped to land on t + dt.
// This is what a fluid simulation needs: a proper-time stepper moves every particle by
// the same PROPER time, so particles at different depths in the potential end up at
// different coordinate times and are no longer simultaneous when SPH pairs them.
// dt/dlambda = k1.x[0] (= u^0 for the timelike H = -1/2 normalization).
template<class T>
BHR_HD inline int AdvanceParticleCoordTime(GeoStateT<T>& s, T M, T a, T rHorizon, T rEscape,
                                           T dt, int maxSub)
{
    const T tEnd = s.x[0] + dt;
    for (int i = 0; i < maxSub && s.x[0] < tEnd; ++i)
    {
        GeoStateT<T> k1 = Rhs<T>(s, M, a);
        T r = KerrRadius<T>(PosOf<T>(s), a);
        T h = AdaptiveStepSize<T>(s, k1, M, r, rHorizon);
        const T u0 = k1.x[0];
        const T tLeft = tEnd - s.x[0];
        GeoStateT<T> next;
        if (u0 > T(1e-9) && tLeft / u0 < h)
        {
            // Final substep: clip it to land on tEnd. h = tLeft/u0 is only first
            // order (u^0 changes across the step, ~1e-4 miss), so correct it once by
            // the ratio of wanted to achieved coordinate advance (k1 is h-independent,
            // so the retry costs three Rhs, on the last substep only).
            h = tLeft / u0;
            next = RK4StepK1<T>(s, M, a, h, k1);
            const T got = next.x[0] - s.x[0];
            if (got > T(0))
            {
                h *= tLeft / got;
                next = RK4StepK1<T>(s, M, a, h, k1);
            }
        }
        else
            next = RK4StepK1<T>(s, M, a, h, k1);
        s = next;
        r = KerrRadius<T>(PosOf<T>(s), a);
        if (r <= rHorizon * T(1.01)) return static_cast<int>(ParticleFlag::Captured);
        if (r >= rEscape)            return static_cast<int>(ParticleFlag::Escaped);
    }
    return static_cast<int>(ParticleFlag::Alive);
}

} // namespace bhr::physics
