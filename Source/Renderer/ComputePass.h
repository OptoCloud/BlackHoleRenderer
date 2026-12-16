#pragma once

// Renderer/ComputePass.h - one compute pipeline and everything it is built from, owned
// together: the reflected descriptor set layouts the pass allocates from, the pipeline
// layout and the pipeline. Create reads the .spv once (module + SPIRV-Reflect), Destroy
// releases every handle, Bind / Push record the usual calls against the right layout.
//
// The set layouts come from the SPIR-V, so a binding the shader does not use is not in
// them: write descriptors only for bindings the shader really reads, or
// vkUpdateDescriptorSets faults on the missing binding.

#include <vulkan/vulkan.h>

#include <cstdint>
#include <vector>

namespace bhr {

class PipelineCache;

// Move-only (a moved-from pass is empty). The owner releases it with Destroy (or reset)
// while the device lives; the destructor only logs a pass that was never released.
struct ComputePass
{
    ComputePass() = default;
    ~ComputePass();
    ComputePass(const ComputePass&)            = delete;
    ComputePass& operator=(const ComputePass&) = delete;
    ComputePass(ComputePass&& other) noexcept;
    ComputePass& operator=(ComputePass&& other) noexcept;

    VkPipeline                         pipeline = VK_NULL_HANDLE;
    VkPipelineLayout                   layout   = VK_NULL_HANDLE;
    std::vector<VkDescriptorSetLayout> setLayouts;   // the first `keepSets` sets; owned
    bool                               ownsLayout = true;
    uint32_t                           pushBytes  = 0;   // reflected push-constant range (offset 0)

    // Build the pass from `spvPath` (entry point "main"). The pass owns the first `keepSets`
    // set layouts (VK_NULL_HANDLE where the shader declares fewer); layouts of any further
    // set are destroyed here, with a warning, since nothing would bind them. keepSets = 0
    // is for a pass that allocates its sets from another pass's layout. `cache` may be null.
    // The shader module is destroyed once the pipeline exists. Throws on failure.
    void Create(VkDevice device, PipelineCache* cache, const char* spvPath, uint32_t keepSets);

    // A pipeline for another entry shader with the same sets and push constants as
    // `layoutOf`: it uses (and does not own) that pass's pipeline layout.
    void CreateSharingLayout(VkDevice device, PipelineCache* cache, const char* spvPath,
                             const ComputePass& layoutOf);

    // Release every owned handle (no-op when empty). Same as reset(); the device is the one
    // the pass was created on.
    void Destroy(VkDevice device);
    void reset() noexcept;

    [[nodiscard]] VkDescriptorSetLayout SetLayout(uint32_t set) const
    {
        return set < setLayouts.size() ? setLayouts[set] : VK_NULL_HANDLE;
    }

    // vkCmdBindPipeline, then `count` descriptor sets from set 0 (none when count is 0).
    void Bind(VkCommandBuffer cmd, const VkDescriptorSet* sets = nullptr, uint32_t count = 0) const;
    // Only the descriptor sets (from set 0), for a loop over sets with the pipeline bound once.
    void BindSets(VkCommandBuffer cmd, const VkDescriptorSet* sets, uint32_t count) const;

    // The whole of `data` as the push constants at offset 0. A struct larger than the
    // shader's push block is logged once (the validation layers report it as an error).
    template<class T>
    void Push(VkCommandBuffer cmd, const T& data) const
    {
        if (sizeof(T) > pushBytes) [[unlikely]]
            WarnPushSize(static_cast<uint32_t>(sizeof(T)));
        vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(T), &data);
    }

private:
    void WarnPushSize(uint32_t bytes) const;
    VkDevice     m_device     = VK_NULL_HANDLE;
    mutable bool m_warnedPush = false;
};

} // namespace bhr
