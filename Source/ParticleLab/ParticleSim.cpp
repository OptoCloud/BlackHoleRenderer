#include "ParticleLab/ParticleSim.h"

#include "Physics/Particle.h"
#include "Physics/KerrSchild.h"
#include "Utils/Math.h"

#include <cmath>

namespace bhr::particlelab {

using namespace bhr::physics;

const char* SpawnName(Spawn s)
{
    switch (s)
    {
        case Spawn::Disk:   return "Disk";
        case Spawn::Ring:   return "Ring";
        case Spawn::Infall: return "Infall";
        case Spawn::Shell:  return "Shell";
        case Spawn::Jet:    return "Jet";
        default:            return "?";
    }
}

namespace {

// Local circular-orbit speed seen by a static observer (Schwarzschild form).
// Approximate for a != 0, but gives a bound orbit seed; clamped away from 2M.
double CircularSpeed(double M, double r)
{
    double denom = r - 2.0 * M;
    if (denom < 0.5 * M) denom = 0.5 * M;
    double v = std::sqrt(M / denom);
    return v < 0.99 ? v : 0.99;
}

DVec3 RandUnit(std::mt19937_64& rng)
{
    std::uniform_real_distribution<double> u(-1.0, 1.0), p(0.0, 6.283185307179586);
    double z = u(rng), phi = p(rng), s = std::sqrt(std::max(0.0, 1.0 - z * z));
    return DVec3(s * std::cos(phi), s * std::sin(phi), z);
}

} // namespace

physics::GeoState ParticleSim::SeedOne()
{
    std::uniform_real_distribution<double> U(0.0, 1.0);
    const double M = m_params.M, a = A();
    const double twoPi = 6.283185307179586;

    DVec3 pos, beta(0.0);

    switch (m_params.spawn)
    {
        case Spawn::Disk:
        {
            // Area-uniform radius, random azimuth, thin vertical spread.
            double ri2 = m_params.rInner * m_params.rInner;
            double ro2 = m_params.rOuter * m_params.rOuter;
            double r   = std::sqrt(ri2 + (ro2 - ri2) * U(m_rng));
            double phi = twoPi * U(m_rng);
            double z   = (U(m_rng) - 0.5) * 2.0 * m_params.thickness;
            pos  = DVec3(r * std::cos(phi), r * std::sin(phi), z);
            double v = m_params.velocityFrac * CircularSpeed(M, r);
            beta = v * DVec3(-std::sin(phi), std::cos(phi), 0.0);   // tangential (prograde)
            break;
        }
        case Spawn::Ring:
        {
            double r   = m_params.rInner;
            double phi = twoPi * U(m_rng);
            pos  = DVec3(r * std::cos(phi), r * std::sin(phi), 0.0);
            double v = m_params.velocityFrac * CircularSpeed(M, r);
            beta = v * DVec3(-std::sin(phi), std::cos(phi), 0.0);
            break;
        }
        case Spawn::Infall:
        {
            // Cold radial plunge from the outer edge (random direction).
            DVec3 dir = RandUnit(m_rng);
            pos  = m_params.rOuter * dir;
            beta = DVec3(0.0);                                       // drop from rest
            break;
        }
        case Spawn::Shell:
        {
            // Isotropic velocities on a sphere — relaxation / scatter test.
            pos = m_params.rOuter * RandUnit(m_rng);
            beta = 0.4 * RandUnit(m_rng);
            break;
        }
        case Spawn::Jet:
        {
            // Near-axis launch along +/- z (polar outflow stub).
            double rc  = m_params.rInner * (0.1 + 0.2 * U(m_rng));
            double phi = twoPi * U(m_rng);
            double sgn = (U(m_rng) < 0.5) ? -1.0 : 1.0;
            pos  = DVec3(rc * std::cos(phi), rc * std::sin(phi), sgn * m_params.rInner);
            beta = DVec3(0.0, 0.0, sgn * 0.6);
            break;
        }
        default: break;
    }

    return SeedTimelikeZamo<double>(pos, beta, M, a);
}

void ParticleSim::Reset(const SimParams& p)
{
    m_params   = p;
    m_rng.seed(p.seed);
    m_rHorizon = OuterHorizon<double>(p.M, A());
    m_rEscape  = std::max(100.0, p.rOuter * 4.0);
    m_captured = m_escaped = 0;

    int n = std::max(0, p.count);
    m_p.resize(n);
    m_flags.assign(n, 0);
    for (auto& s : m_p) s = SeedOne();

    // Make the active backend resident with this freshly seeded population.
    if (m_backend) m_backend->Upload(m_p.data(), n);
}

void ParticleSim::Step(double dt, bool downloadStates)
{
    if (!m_backend || m_p.empty()) return;

    // State is device-resident: the backend steps its own buffer in place (no
    // per-frame full upload). We only pull the cheap flags to drive respawn and
    // the full state for the CPU splat renderer, then push the recycled
    // particles back sparsely. Capture/escape stays on the host — it owns the
    // RNG + spawn params.
    particle::StepParams sp;
    sp.M = m_params.M; sp.a = A();
    sp.rHorizon = m_rHorizon; sp.rEscape = m_rEscape;
    sp.dt = dt; sp.maxSub = 64;

    m_backend->Step(sp);
    if (downloadStates)
        m_backend->DownloadStates(m_p.data());   // for the CPU renderer; skipped on the interop path
    m_backend->DownloadFlags(m_flags.data());

    m_reseedIdx.clear();
    m_reseedState.clear();
    for (size_t i = 0; i < m_p.size(); ++i)
    {
        const auto f = static_cast<physics::ParticleFlag>(m_flags[i]);
        if (f == physics::ParticleFlag::Captured)      ++m_captured;
        else if (f == physics::ParticleFlag::Escaped)  ++m_escaped;
        else                                           continue;

        physics::GeoState s = SeedOne();
        m_p[i] = s;                          // host snapshot: respawn shows this frame
        m_reseedIdx.push_back(static_cast<int>(i));
        m_reseedState.push_back(s);
    }

    // Push only the recycled particles back to the backend (scatter), so the
    // device stays in sync without re-uploading the whole set.
    if (!m_reseedIdx.empty())
        m_backend->Reseed(m_reseedIdx.data(), m_reseedState.data(), static_cast<int>(m_reseedIdx.size()));
}

} // namespace bhr::particlelab
