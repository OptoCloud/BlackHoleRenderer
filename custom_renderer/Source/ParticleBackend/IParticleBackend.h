#pragma once

// ParticleBackend/IParticleBackend.h — backend-neutral interface for advancing
// massive particles on Kerr geodesics, mirroring IGeodesicBackend /
// IPostProcessBackend. Two implementations run the SAME BHR_HD core
// (physics::AdvanceParticleCoordTime):
//
//   cuda::CudaParticleBackend — NVIDIA GPUs; one device thread per particle.
//   cpu::CpuParticleBackend   — everything else; the shared Utils/ThreadPool.
//
// The backend OWNS the particle state buffer (device-resident for CUDA, a plain
// host buffer for CPU). State stays put across frames: the host uploads seeds
// once (Upload), advances in place every frame (Step) with no per-frame full
// transfer, and only pulls data back when it actually needs it — cheap flags
// after every Step (DownloadFlags) to drive respawn, and the full state
// (DownloadStates) for the CPU splat renderer. Recycled particles are pushed
// back sparsely (Reseed) rather than re-uploading the whole set. The host owns
// respawn (it has the RNG + spawn params); the backend only steps + reports
// flags. Once a GPU renderer exists DownloadStates can be dropped entirely and
// the state never has to leave the device.

#include "Physics/Geodesic.h"

#include <cstdint>

namespace bhr::particle {

struct StepParams
{
    double M        = 1.0;
    double a        = 0.0;    // spin (a = spin*M)
    double rHorizon = 2.0;
    double rEscape  = 100.0;
    double dt       = 2.0;    // COORDINATE time advanced this Step() (shared by all particles)
    int    maxSub   = 64;     // adaptive substeps cap per particle
};

// SPH fluid parameters. When enabled, the backend computes a covariant
// pressure + artificial-viscosity 4-force each Step and kicks p_mu before the
// geodesic drift, so the particle gas behaves as a viscous fluid (the viscosity
// transports angular momentum -> the disk accretes). enabled=false ==> exact
// geodesics (regression). Implemented on the CUDA backend; the CPU backend
// ignores it (pure geodesics).
struct SphParams
{
    bool   enabled   = false;
    float  h         = 1.5f;      // smoothing length (KS Cartesian units)
    float  mass      = 1.0f;      // per-particle mass
    float  gamma     = 1.6667f;   // adiabatic index
    float  alphaVisc = 0.5f;      // Monaghan artificial-viscosity alpha (shear/bulk)
    float  betaVisc  = 1.0f;      // Monaghan artificial-viscosity beta (high-Mach)
    float  domainHalf = 220.0f;   // neighbor-grid half-extent (clamps escapers)

    // Thermodynamics. Ideal-gas EOS P = (gamma-1) * rho * u, where u is the
    // per-particle specific internal energy. u evolves by PdV work + viscous
    // heating, minus radiative cooling. u0 sets the initial temperature (and
    // hence the pressure scale, like the old polytropic K did).
    float  u0        = 0.004f;    // initial specific internal energy. c_s = sqrt(gamma(gamma-1)u) ~ 0.07c:
                                  // H/r = c_s/v_K ~ 0.2 at r = 10 M, a disk. (0.05 gave c_s ~ 0.24c ~ v_K: a ball.)
    float  coolTime  = 0.0f;      // radiative cooling time (0 = adiabatic, no cooling)
    float  uFloor    = 1e-4f;     // minimum u (keeps pressure positive)

    // Resolution. With adaptiveH the smoothing length follows the local spacing,
    // h_i = eta (m/rho_i)^(1/3), clamped to [h/hMinDiv, h]; `h` is then the MAXIMUM
    // smoothing length (it also sizes the neighbour grid).
    bool   adaptiveH = true;
    float  eta       = 1.3f;      // ~55 neighbours for the cubic spline
    float  hMinDiv   = 12.0f;     // smallest h = h / hMinDiv

    // Balsara switch: artificial viscosity only where the flow compresses, not in
    // pure shear (a Keplerian disk is pure shear).
    bool   balsara   = true;

    // Stochastic solenoidal stirring, the stand-in for MRI turbulence. turbAlpha is
    // the Shakura-Sunyaev-like alpha: turbulent speed ~ sqrt(turbAlpha) c_s. 0 = off.
    float  turbAlpha  = 0.05f;
    float  turbLambda = 3.0f;     // largest stirring wavelength (KS units)

    // Heat conduction between neighbours (Price 2008 artificial conductivity). 0 = off.
    float  condAlpha = 1.0f;

    // Cooling law: false = uniform exp(-t/coolTime); true = coolTime scaled by
    // (rhoMean/rho) sqrt(u0/u), a two-body emissivity (thermally unstable: clumps).
    bool   localCooling = true;

    int    maxSubsteps = 8;       // CFL sub-steps per Step() (cost cap)
};

class IParticleBackend
{
public:
    virtual ~IParticleBackend() = default;

    // Returns false if this backend cannot run here (CUDA: no usable device).
    // The CPU backend always succeeds — that is what guarantees a fallback.
    virtual bool Init() = 0;
    virtual void Shutdown() = 0;

    // Replace the resident particle set with `count` states (host -> backend).
    // Grows capacity as needed and becomes the new resident count. Call on
    // Reset() / particle-count change.
    virtual void Upload(const physics::GeoState* states, int count) = 0;

    // Overwrite the resident states at `indices[0..n)` with `states[0..n)`
    // (sparse host -> backend). Recycles captured/escaped particles without
    // re-uploading the whole set. No-op when n <= 0.
    virtual void Reseed(const int* indices, const physics::GeoState* states, int n) = 0;

    // Advance every resident particle in place by ~dTau, writing a
    // physics::ParticleFlag per particle into the backend's flag buffer. No host
    // transfer. Blocks until done.
    virtual void Step(const StepParams& p) = 0;

    // Configure SPH fluid forces. Default no-op (CPU backend = pure geodesics).
    virtual void SetSphParams(const SphParams&) {}

    // Pull the per-particle flags from the last Step (host buffer must hold the
    // resident count). Cheap — one byte per particle — so it can run every step.
    virtual void DownloadFlags(uint8_t* flags) = 0;

    // Pull the full resident state (host buffer must hold the resident count).
    // This is the expensive read; only the CPU splat renderer needs it.
    virtual void DownloadStates(physics::GeoState* states) = 0;

    virtual const char* Name() const = 0;
    virtual bool        IsAvailable() const = 0;
};

} // namespace bhr::particle
