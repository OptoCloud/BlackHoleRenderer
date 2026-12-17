#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>
#include <vulkan/vulkan.h>

namespace bhr {

// --------------------------------------------------------------------------
// SpirvReflect - extract descriptor set layouts + push constants from a
// compiled SPIR-V binary using SPIRV-Reflect.
//
// Every pipeline creation used to carry ~100-150 lines of hand-maintained
// VkDescriptorSetLayoutBinding arrays that had to stay in sync with the
// HLSL source. When the two drifted the result was a silently-misbound
// descriptor. This helper removes the duplication: compile the SPV, feed
// it to ReflectCompute(), get back the exact bindings the shader uses.
//
// The returned layouts/ranges are suitable for direct use with
// vkCreateDescriptorSetLayout / vkCreatePipelineLayout. Ownership of the
// VkDescriptorSetLayout handles transfers to the caller - destroy them in
// your renderer's Shutdown() as usual.
// --------------------------------------------------------------------------

struct ReflectedShader
{
    std::string                            entryPoint;
    VkShaderStageFlags                     stage = 0;
    uint32_t                               threadGroupSize[3] = {1, 1, 1};

    // Per descriptor-set bindings, indexed by set number. Sets that the
    // shader doesn't touch are left empty. Index 0 = set 0, etc.
    std::vector<std::vector<VkDescriptorSetLayoutBinding>> setBindings;

    // Push constant ranges (usually just one entry for compute shaders).
    std::vector<VkPushConstantRange>       pushRanges;

    // Convenience: number of sets actually used (max set index + 1).
    uint32_t SetCount() const { return static_cast<uint32_t>(setBindings.size()); }
};

/// Reflect a compiled SPIR-V blob loaded from disk. Returns ownership of
/// the parsed layout to the caller. Throws on reflection failure.
ReflectedShader ReflectSpirvFile(const std::filesystem::path& spvPath);

/// Reflect an in-memory SPIR-V blob. Size is in bytes.
ReflectedShader ReflectSpirvBytes(const void* data, size_t sizeBytes);

/// Create every VkDescriptorSetLayout required by a ReflectedShader. The
/// returned vector has one entry per set (including empty sets, which get
/// an empty layout handle). Ownership transfers to the caller.
std::vector<VkDescriptorSetLayout>
CreateDescriptorSetLayouts(VkDevice device, const ReflectedShader& shader);

/// Convenience: create a pipeline layout from a ReflectedShader and its
/// already-created descriptor set layouts.
VkPipelineLayout CreatePipelineLayout(VkDevice device,
                                      const ReflectedShader& shader,
                                      const std::vector<VkDescriptorSetLayout>& setLayouts);

// ComputePass (Renderer/ComputePass.h) builds a whole compute pass from a .spv with these.

} // namespace bhr
