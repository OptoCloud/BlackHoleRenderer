#pragma once

// ParticleBackend/CpuParticleBackend.h - the always-available particle backend.
// Owns a host-side state buffer and advances it on the shared Utils/ThreadPool,
// running the shared
// physics::AdvanceParticleCoordTime. "Device-resident" is trivial here - the buffer is
// already host memory - so Upload/Download are plain copies, kept only to
// satisfy the one backend interface the CUDA path needs.

#include "ParticleBackend/IParticleBackend.h"

#include <cstdint>
#include <vector>

namespace bhr::particle::cpu {

class CpuParticleBackend final : public IParticleBackend
{
public:
    bool Init() override { return true; }
    void Shutdown() override {}

    void Upload(const physics::GeoState* states, int count) override;
    void Reseed(const int* indices, const physics::GeoState* states, int n) override;
    void Step(const StepParams& p) override;
    void DownloadFlags(uint8_t* flags) override;
    void DownloadStates(physics::GeoState* states) override;

    const char* Name() const override { return "CPU"; }
    bool        IsAvailable() const override { return true; }

private:
    std::vector<physics::GeoState> m_states;
    std::vector<uint8_t>           m_flags;
};

} // namespace bhr::particle::cpu
