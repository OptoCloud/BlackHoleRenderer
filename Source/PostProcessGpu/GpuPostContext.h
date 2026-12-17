#pragma once

// PostProcessGpu/GpuPostContext.h - the device objects the GPU post chain and its lens kernel
// cache are built with.

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.h>

#include <cstdint>
#include <string>

namespace bhr {

class DescriptorAllocator;
class PipelineCache;

struct GpuPostContext
{
    VkDevice             device      = VK_NULL_HANDLE;
    VmaAllocator         allocator   = VK_NULL_HANDLE;
    DescriptorAllocator* descriptors = nullptr;
    PipelineCache*       cache       = nullptr;      // may be null
    VkQueue              queue       = VK_NULL_HANDLE; // big uploads (one-shot submits)
    uint32_t             queueFamily = 0;
    std::string          shaderDir   = "Shaders";    // where Post/*.spv are
};

} // namespace bhr
