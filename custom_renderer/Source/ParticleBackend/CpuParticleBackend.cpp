#include "ParticleBackend/CpuParticleBackend.h"

#include "Physics/Particle.h"

#include <algorithm>
#include <cstring>
#include <vector>

#include "Utils/ThreadPool.h"

namespace bhr::particle::cpu {

void CpuParticleBackend::Upload(const physics::GeoState* states, int count)
{
    if (count < 0) count = 0;
    m_states.assign(states, states + count);
    m_flags.assign((size_t)count, 0);
}

void CpuParticleBackend::Reseed(const int* indices, const physics::GeoState* states, int n)
{
    for (int k = 0; k < n; ++k)
    {
        int i = indices[k];
        if (i >= 0 && i < (int)m_states.size()) m_states[i] = states[k];
    }
}

void CpuParticleBackend::Step(const StepParams& p)
{
    const int count = (int)m_states.size();
    if (count <= 0) return;

    physics::GeoState* states = m_states.data();
    uint8_t*           flags  = m_flags.data();

    // The shared pool hands out contiguous blocks, so each thread stays on its own
    // cache lines (no false sharing on the adjacent `flags` bytes).
    bhr::ParallelFor(static_cast<size_t>(count), [&](size_t i)
    {
        flags[i] = (uint8_t)physics::AdvanceParticleCoordTime<double>(
            states[i], p.M, p.a, p.rHorizon, p.rEscape, p.dt, p.maxSub);
    });
}

void CpuParticleBackend::DownloadFlags(uint8_t* flags)
{
    if (!m_flags.empty()) std::memcpy(flags, m_flags.data(), m_flags.size());
}

void CpuParticleBackend::DownloadStates(physics::GeoState* states)
{
    if (!m_states.empty())
        std::memcpy(states, m_states.data(), m_states.size() * sizeof(physics::GeoState));
}

} // namespace bhr::particle::cpu
