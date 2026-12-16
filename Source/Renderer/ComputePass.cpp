#include "ComputePass.h"
#include "BootProgress.h"

#include "Renderer/PipelineCache.h"
#include "Renderer/SpirvReflect.h"
#include "Utils/FileIO.h"
#include "Utils/Log.h"
#include "Renderer/VkCheck.h"

#include <stdexcept>
#include <string>

namespace bhr {

namespace {

// The module only has to live until the pipeline is created.
struct LoadedShader
{
    VkShaderModule  module = VK_NULL_HANDLE;
    ReflectedShader reflected;
};

LoadedShader LoadShader(VkDevice device, const char* spvPath)
{
    const std::vector<uint8_t> code = ReadBinaryFile(spvPath);
    if (code.empty())
        throw std::runtime_error(std::string("ComputePass: empty .spv file ") + spvPath);

    LoadedShader out;
    out.reflected = ReflectSpirvBytes(code.data(), code.size());

    VkShaderModuleCreateInfo info{};
    info.sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    info.codeSize = code.size();
    info.pCode    = reinterpret_cast<const uint32_t*>(code.data());
    if (vkCreateShaderModule(device, &info, nullptr, &out.module) != VK_SUCCESS)
        throw std::runtime_error(std::string("Failed to create shader module: ") + spvPath);
    LOG_DEBUG("Loaded shader: {}", spvPath);
    return out;
}

VkPipeline MakePipeline(VkDevice device, PipelineCache* cache, VkShaderModule module, VkPipelineLayout layout)
{
    if (cache)
        return cache->CreateComputePipeline(device, module, layout);

    VkComputePipelineCreateInfo info{};
    info.sType        = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    info.stage.sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    info.stage.stage  = VK_SHADER_STAGE_COMPUTE_BIT;
    info.stage.module = module;
    info.stage.pName  = "main";
    info.layout       = layout;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VK_CHECK(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline));
    return pipeline;
}

// End of the push-constant range starting at offset 0 (0 without push constants).
uint32_t PushBytes(const ReflectedShader& r)
{
    uint32_t bytes = 0;
    for (const VkPushConstantRange& pc : r.pushRanges)
        if (pc.offset == 0 && pc.size > bytes) bytes = pc.size;
    return bytes;
}

} // namespace

void ComputePass::Create(VkDevice device, PipelineCache* cache, const char* spvPath, uint32_t keepSets)
{
    LoadedShader shader = LoadShader(device, spvPath);
    std::vector<VkDescriptorSetLayout> layouts = CreateDescriptorSetLayouts(device, shader.reflected);
    layout     = CreatePipelineLayout(device, shader.reflected, layouts);
    ownsLayout = true;
    pushBytes  = PushBytes(shader.reflected);
    boot::Notify(spvPath);
    pipeline   = MakePipeline(device, cache, shader.module, layout);
    vkDestroyShaderModule(device, shader.module, nullptr);

    // The pipeline layout no longer needs the set layouts; the pass keeps the ones its
    // owner allocates descriptor sets from.
    if (layouts.size() > keepSets)
    {
        if (keepSets > 0)
            LOG_WARN("{}: the shader declares {} descriptor sets, the pass binds {}", spvPath, layouts.size(), keepSets);
        for (size_t i = keepSets; i < layouts.size(); ++i)
            if (layouts[i]) vkDestroyDescriptorSetLayout(device, layouts[i], nullptr);
    }
    layouts.resize(keepSets, VK_NULL_HANDLE);
    setLayouts = std::move(layouts);
}

void ComputePass::CreateSharingLayout(VkDevice device, PipelineCache* cache, const char* spvPath,
                                      const ComputePass& layoutOf)
{
    LoadedShader shader = LoadShader(device, spvPath);
    layout     = layoutOf.layout;
    ownsLayout = false;
    pushBytes  = layoutOf.pushBytes;   // the shared layout's range is what the pipeline gets
    boot::Notify(spvPath);
    pipeline   = MakePipeline(device, cache, shader.module, layout);
    vkDestroyShaderModule(device, shader.module, nullptr);
    setLayouts.clear();
}

void ComputePass::Destroy(VkDevice device)
{
    if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
    if (layout && ownsLayout) vkDestroyPipelineLayout(device, layout, nullptr);
    for (VkDescriptorSetLayout l : setLayouts)
        if (l) vkDestroyDescriptorSetLayout(device, l, nullptr);
    pipeline = VK_NULL_HANDLE;
    layout   = VK_NULL_HANDLE;
    setLayouts.clear();
    ownsLayout = true;
    pushBytes  = 0;
}

void ComputePass::Bind(VkCommandBuffer cmd, const VkDescriptorSet* sets, uint32_t count) const
{
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    if (count > 0)
        BindSets(cmd, sets, count);
}

void ComputePass::BindSets(VkCommandBuffer cmd, const VkDescriptorSet* sets, uint32_t count) const
{
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, count, sets, 0, nullptr);
}

void ComputePass::WarnPushSize(uint32_t bytes) const
{
    if (m_warnedPush) return;
    m_warnedPush = true;
    LOG_WARN("ComputePass: pushing {} bytes of push constants into a {}-byte range", bytes, pushBytes);
}

} // namespace bhr
