#pragma once

// ParticleLab/ParticleSim.h — host-side massive-particle simulation for the
// standalone ParticleLab tool. Holds a flat array of timelike GeoStates and
// advances them on exact Kerr geodesics via Physics/Particle.h. No fluid yet
// (v0); SPH forces fold into the per-step path later.
//
// Spin axis is Kerr-Schild +z (KerrRadius's a²z² term), so the accretion disk
// lives in the z=0 plane and azimuth is in the xy-plane.

#include "Physics/Geodesic.h"
#include "ParticleBackend/IParticleBackend.h"

#include <cstdint>
#include <random>
#include <vector>

namespace bhr::particlelab {

enum class Spawn : int { Disk = 0, Ring, Infall, Shell, Jet, Count };
const char* SpawnName(Spawn s);

struct SimParams
{
    double   M            = 1.0;     // black-hole mass (geometric units)
    double   spin         = 0.6;     // a/M in [0,1)
    int      count        = 12000;   // particle count
    Spawn    spawn        = Spawn::Disk;
    double   rInner       = 6.0;     // inner edge (~ISCO for a=0)
    double   rOuter       = 24.0;    // outer edge
    double   thickness    = 0.6;     // disk half-thickness (vertical spread)
    double   velocityFrac = 1.0;     // multiple of the local circular speed
    uint32_t seed         = 1234;
};

class ParticleSim
{
public:
    // Selects the compute backend (CPU/CUDA). Non-owning — the app owns the
    // backend instances and may switch the active one at runtime. The current
    // particle state is (re)uploaded so a runtime switch is seamless: the new
    // backend becomes resident with exactly the population the old one had.
    void SetBackend(particle::IParticleBackend* b)
    {
        m_backend = b;
        if (m_backend)
        {
            if (!m_p.empty()) m_backend->Upload(m_p.data(), static_cast<int>(m_p.size()));
            m_backend->SetSphParams(m_sph);   // re-apply on switch
        }
    }

    // SPH fluid parameters (forwarded to the active backend; CPU ignores them).
    void SetSph(const particle::SphParams& s)
    {
        m_sph = s;
        if (m_backend) m_backend->SetSphParams(s);
    }
    const particle::SphParams& Sph() const { return m_sph; }
    const char* BackendName() const { return m_backend ? m_backend->Name() : "none"; }

    // (Re)seed all particles from `p`. Cheap enough to call on any param edit.
    void Reset(const SimParams& p);

    // Advance every particle by `dt` of COORDINATE time (adaptive substeps, clipped).
    // Captured/escaped particles are recycled back into the spawn distribution
    // so the population stays alive and constant. `downloadStates` pulls the full
    // state back into Particles() for the CPU renderer; pass false when rendering
    // straight from the backend (CUDA interop) to skip the big D2H readback.
    void Step(double dt, bool downloadStates = true);

    // Force a host snapshot from the active backend (used before switching
    // backends, since the interop path may have skipped per-frame downloads).
    void SyncHostState() { if (m_backend && !m_p.empty()) m_backend->DownloadStates(m_p.data()); }

    const std::vector<physics::GeoState>& Particles() const { return m_p; }
    const SimParams& Params() const { return m_params; }
    int    Alive() const { return static_cast<int>(m_p.size()); }
    double Spin()  const { return m_params.spin; }
    double Mass()  const { return m_params.M; }
    double A()     const { return m_params.spin * m_params.M; }
    long   Captured() const { return m_captured; }
    long   Escaped()  const { return m_escaped; }

private:
    physics::GeoState SeedOne();

    SimParams                      m_params;
    std::vector<physics::GeoState> m_p;
    std::vector<uint8_t>           m_flags;     // per-particle step outcome
    std::vector<int>               m_reseedIdx;   // recycled-particle indices (scratch)
    std::vector<physics::GeoState> m_reseedState; // recycled-particle seeds (scratch)
    particle::IParticleBackend*    m_backend = nullptr;
    particle::SphParams            m_sph;
    double                         m_rHorizon = 2.0;
    double                         m_rEscape  = 100.0;
    long                           m_captured = 0, m_escaped = 0;
    std::mt19937_64                m_rng{1234};
};

} // namespace bhr::particlelab
