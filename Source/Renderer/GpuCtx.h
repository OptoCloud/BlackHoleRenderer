#pragma once

// Renderer/GpuCtx.h - the device-wide handles every GPU pass is created with, passed as one
// value instead of five. Owned by the Renderer (Renderer::Gpu()); the pointers stay valid
// for its lifetime.

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.h>

namespace bhr {

class DescriptorAllocator;
class PipelineCache;

struct GpuCtx
{
    VkDevice             device              = VK_NULL_HANDLE;
    VkPhysicalDevice     physicalDevice      = VK_NULL_HANDLE;
    VmaAllocator         allocator           = VK_NULL_HANDLE;
    DescriptorAllocator* descriptorAllocator = nullptr;
    PipelineCache*       pipelineCache       = nullptr;
};

} // namespace bhr
