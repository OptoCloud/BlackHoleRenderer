#pragma once

#include "ParticleBackend/VolumeParticle.h"
#include "Renderer/Buffer.h"
#include "Renderer/Image.h"
#include "Renderer/FrameResources.h"
#include "Utils/Math.h"

#include <array>

namespace bhr::particlelab {

struct VolumeRenderParams
{
    Mat4 viewProj{1.0f};
    Vec3 camera{0.0f};
    float horizonRadius = 2.0f;
    float halfExtent = 32.0f;
    float particleMass = 1.0f;
    float extinction = 0.08f;
    float emission = 2.0f;
    float albedo = 0.65f;
    float lightIntensity = 5.0f;
    float energyRange = 0.02f;
    float exposure = 1.0f;
    int gridSize = 64;
    int resolutionDivisor = 2;
    int bounces = 1;
    bool denoise = true;
};

struct VolumeRenderSource
{
    VkBuffer externalBuffer = VK_NULL_HANDLE;
    const particle::VolumeParticle* cpuParticles = nullptr;
    uint32_t count = 0;
};

// Mass/energy deposition -> density grid -> stochastic scattering paths -> display.
// Work is bounded by grid size, trace resolution, and at most two scatter bounces.
class ParticleVolumeRenderer
{
public:
    void Init(VkDevice device, VkPhysicalDevice physicalDevice, VmaAllocator allocator);
    void SetTarget(VkImageView target, uint32_t width, uint32_t height);
    void Record(VkCommandBuffer cmd, uint32_t frame, const VolumeRenderSource& source,
                const VolumeRenderParams& params, bool sceneChanged);
    void Shutdown();
    double GpuMilliseconds() const { return m_gpuMs; }
    uint32_t AccumulatedSamples() const { return m_samples; }

private:
    void EnsureResources(uint32_t frame, uint32_t count, int gridSize, int divisor);
    VkDevice m_device = VK_NULL_HANDLE;
    VmaAllocator m_allocator = VK_NULL_HANDLE;
    VkImageView m_target = VK_NULL_HANDLE;
    uint32_t m_width = 0, m_height = 0;
    VkDescriptorSetLayout m_layout = VK_NULL_HANDLE;
    VkPipelineLayout m_pipelineLayout = VK_NULL_HANDLE;
    VkDescriptorPool m_pool = VK_NULL_HANDLE;
    std::array<VkPipeline,5> m_pipelines{};
    std::array<VkDescriptorSet,FRAMES_IN_FLIGHT> m_sets{};
    std::array<Buffer,FRAMES_IN_FLIGHT> m_particles{}, m_accum{}, m_grid{}, m_uniforms{};
    std::array<uint32_t,FRAMES_IN_FLIGHT> m_capacity{}, m_gridCapacity{};
    Image m_history;
    bool m_historyInitialized = false, m_havePrevious = false;
    uint32_t m_frameNumber = 0, m_samples = 0;
    VolumeRenderParams m_previous;
    VkQueryPool m_queries = VK_NULL_HANDLE;
    std::array<bool,FRAMES_IN_FLIGHT> m_queryWritten{};
    double m_timestampPeriod = 0.0, m_gpuMs = 0.0;
};

} // namespace bhr::particlelab
