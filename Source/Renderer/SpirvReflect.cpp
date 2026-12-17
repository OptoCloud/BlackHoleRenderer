#include "SpirvReflect.h"

#include "Utils/FileIO.h"
#include "Utils/Log.h"
#include "Renderer/VkCheck.h"

// vcpkg ships two copies of this header: a good one at
// include/spirv-reflect/spirv_reflect.h (colocated with spirv.h) and a
// broken duplicate at include/spirv_reflect.h whose relative include path
// doesn't resolve in the install. Vulkan::Headers puts include/ on the
// search path, so a bare <spirv_reflect.h> picks the broken one first.
// Including via the subdirectory bypasses the duplicate.
#include <spirv-reflect/spirv_reflect.h>

#include <algorithm>
#include <stdexcept>

namespace bhr {

namespace {

VkShaderStageFlags SpvStageToVk(SpvReflectShaderStageFlagBits s)
{
    switch (s)
    {
        case SPV_REFLECT_SHADER_STAGE_COMPUTE_BIT:  return VK_SHADER_STAGE_COMPUTE_BIT;
        case SPV_REFLECT_SHADER_STAGE_VERTEX_BIT:   return VK_SHADER_STAGE_VERTEX_BIT;
        case SPV_REFLECT_SHADER_STAGE_FRAGMENT_BIT: return VK_SHADER_STAGE_FRAGMENT_BIT;
        default: return 0;
    }
}

[[noreturn]] void ThrowReflect(const char* what, SpvReflectResult r)
{
    throw std::runtime_error(std::string("SPIRV-Reflect: ") + what
        + " (code " + std::to_string(static_cast<int>(r)) + ")");
}

} // namespace

ReflectedShader ReflectSpirvFile(const std::filesystem::path& spvPath)
{
    auto bytes = ReadBinaryFile(spvPath);
    if (bytes.empty())
        throw std::runtime_error("SPIRV-Reflect: empty .spv file " + spvPath.string());
    return ReflectSpirvBytes(bytes.data(), bytes.size());
}

ReflectedShader ReflectSpirvBytes(const void* data, size_t sizeBytes)
{
    SpvReflectShaderModule mod{};
    SpvReflectResult r = spvReflectCreateShaderModule(sizeBytes, data, &mod);
    if (r != SPV_REFLECT_RESULT_SUCCESS)
        ThrowReflect("spvReflectCreateShaderModule failed", r);

    ReflectedShader out;
    out.entryPoint = mod.entry_point_name ? mod.entry_point_name : "main";
    out.stage      = SpvStageToVk(mod.shader_stage);
    // Local workgroup size (available for compute).
    if (mod.entry_point_count > 0)
    {
        out.threadGroupSize[0] = mod.entry_points[0].local_size.x;
        out.threadGroupSize[1] = mod.entry_points[0].local_size.y;
        out.threadGroupSize[2] = mod.entry_points[0].local_size.z;
    }

    // ---- Descriptor sets ----
    uint32_t setCount = 0;
    r = spvReflectEnumerateDescriptorSets(&mod, &setCount, nullptr);
    if (r != SPV_REFLECT_RESULT_SUCCESS)
        ThrowReflect("spvReflectEnumerateDescriptorSets (count) failed", r);

    std::vector<SpvReflectDescriptorSet*> sets(setCount);
    r = spvReflectEnumerateDescriptorSets(&mod, &setCount, sets.data());
    if (r != SPV_REFLECT_RESULT_SUCCESS)
        ThrowReflect("spvReflectEnumerateDescriptorSets (fetch) failed", r);

    // Determine the highest set number so we can size setBindings correctly.
    uint32_t highestSet = 0;
    for (auto* s : sets) highestSet = std::max(highestSet, s->set);
    out.setBindings.resize(sets.empty() ? 0 : (highestSet + 1));

    for (auto* s : sets)
    {
        auto& bindings = out.setBindings[s->set];
        bindings.reserve(s->binding_count);
        for (uint32_t i = 0; i < s->binding_count; ++i)
        {
            const SpvReflectDescriptorBinding* b = s->bindings[i];

            VkDescriptorSetLayoutBinding lb{};
            lb.binding         = b->binding;
            lb.descriptorType  = static_cast<VkDescriptorType>(b->descriptor_type);
            lb.descriptorCount = 1;
            // Arrays of descriptors - sum all dimensions.
            for (uint32_t d = 0; d < b->array.dims_count; ++d)
                lb.descriptorCount *= b->array.dims[d];
            lb.stageFlags      = out.stage;
            bindings.push_back(lb);
        }

        // Sort by binding number for sequential access.
        std::sort(bindings.begin(), bindings.end(),
                  [](const VkDescriptorSetLayoutBinding& a,
                     const VkDescriptorSetLayoutBinding& b)
                  { return a.binding < b.binding; });

        // HLSL's Texture + Sampler pattern at the same [[vk::binding]] slot
        // compiles to two SPIR-V variables (SAMPLED_IMAGE + SAMPLER) sharing
        // the same (set, binding). Vulkan allows a single
        // COMBINED_IMAGE_SAMPLER descriptor to back both accesses, but it
        // does NOT allow two VkDescriptorSetLayoutBindings with the same
        // binding number. Merge them here.
        for (size_t i = 0; i + 1 < bindings.size(); /* incremented below */)
        {
            if (bindings[i].binding == bindings[i + 1].binding)
            {
                VkDescriptorType a = bindings[i].descriptorType;
                VkDescriptorType c = bindings[i + 1].descriptorType;
                bool pair =
                    (a == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE && c == VK_DESCRIPTOR_TYPE_SAMPLER) ||
                    (a == VK_DESCRIPTOR_TYPE_SAMPLER       && c == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
                if (pair)
                {
                    bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                    bindings.erase(bindings.begin() + i + 1);
                    continue;
                }
            }
            ++i;
        }
    }

    // ---- Push constants ----
    uint32_t pcBlockCount = 0;
    r = spvReflectEnumeratePushConstantBlocks(&mod, &pcBlockCount, nullptr);
    if (r != SPV_REFLECT_RESULT_SUCCESS)
        ThrowReflect("spvReflectEnumeratePushConstantBlocks (count) failed", r);

    std::vector<SpvReflectBlockVariable*> pcBlocks(pcBlockCount);
    r = spvReflectEnumeratePushConstantBlocks(&mod, &pcBlockCount, pcBlocks.data());
    if (r != SPV_REFLECT_RESULT_SUCCESS)
        ThrowReflect("spvReflectEnumeratePushConstantBlocks (fetch) failed", r);

    for (auto* blk : pcBlocks)
    {
        VkPushConstantRange pc{};
        pc.stageFlags = out.stage;
        pc.offset     = blk->offset;
        pc.size       = blk->size;
        out.pushRanges.push_back(pc);
    }

    spvReflectDestroyShaderModule(&mod);
    return out;
}

std::vector<VkDescriptorSetLayout>
CreateDescriptorSetLayouts(VkDevice device, const ReflectedShader& shader)
{
    std::vector<VkDescriptorSetLayout> out;
    out.reserve(shader.setBindings.size());

    for (const auto& bindings : shader.setBindings)
    {
        VkDescriptorSetLayoutCreateInfo info{};
        info.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        info.bindingCount = static_cast<uint32_t>(bindings.size());
        info.pBindings    = bindings.empty() ? nullptr : bindings.data();

        VkDescriptorSetLayout layout = VK_NULL_HANDLE;
        VK_CHECK(vkCreateDescriptorSetLayout(device, &info, nullptr, &layout));
        out.push_back(layout);
    }
    return out;
}

VkPipelineLayout CreatePipelineLayout(VkDevice device,
                                      const ReflectedShader& shader,
                                      const std::vector<VkDescriptorSetLayout>& setLayouts)
{
    VkPipelineLayoutCreateInfo info{};
    info.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    info.setLayoutCount         = static_cast<uint32_t>(setLayouts.size());
    info.pSetLayouts            = setLayouts.empty() ? nullptr : setLayouts.data();
    info.pushConstantRangeCount = static_cast<uint32_t>(shader.pushRanges.size());
    info.pPushConstantRanges    = shader.pushRanges.empty() ? nullptr : shader.pushRanges.data();

    VkPipelineLayout layout = VK_NULL_HANDLE;
    VK_CHECK(vkCreatePipelineLayout(device, &info, nullptr, &layout));
    return layout;
}

} // namespace bhr
