#pragma once

// CudaBackend/VulkanCudaInterop.h - Vulkan-side half of the CUDA<->Vulkan
// shared buffer/semaphore. Deliberately a plain linear
// buffer, not an image: "buffer interop is boring, boring is good" - image
// interop adds tiling/layout/format-compatibility concerns this doesn't need,
// since the consumer on the Vulkan side is a copy into existing storage
// images, not direct sampling.
//
// Allocated with raw vkCreateBuffer/vkAllocateMemory rather than through the
// VMA-based Buffer wrapper used elsewhere in Source/Renderer: these are a
// pair of long-lived, one-off resources (not part of VMA's per-frame
// alloc/free pool), and VMA does not expose a way to chain
// VkExportMemoryAllocateInfo into the underlying vkAllocateMemory call.

#include <vulkan/vulkan.h>

#include <cstdint>

namespace bhr::cuda {

// A Vulkan buffer backed by externally-exportable memory. CudaBackend imports
// the handle from GetMemoryHandle() via cudaImportExternalMemory.
class InteropBuffer
{
public:
    void Create(VkDevice device, VkPhysicalDevice physicalDevice, VkDeviceSize size,
                VkBufferUsageFlags usage);
    void Destroy(VkDevice device);

    VkBuffer     GetBuffer() const { return m_buffer; }
    VkDeviceSize GetSize() const { return m_size; }
    // The actual VkDeviceMemory allocation size (>= GetSize() after alignment).
    // cudaImportExternalMemory's handle desc MUST use THIS, not the buffer size -
    // a size mismatch makes the mapped device pointer fail to alias the buffer.
    VkDeviceSize GetAllocationSize() const { return m_allocSize; }

    // OS handle to the underlying memory:
    //   Linux:   a POSIX fd  (VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT)
    //   Windows: a HANDLE    (VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT)
    // The fd variant transfers ownership to the caller on each call (POSIX
    // semantics for VkMemoryGetFdInfoKHR) - call exactly once per consumer,
    // immediately before importing into CUDA.
    void* GetMemoryHandle(VkDevice device) const;

private:
    VkBuffer       m_buffer    = VK_NULL_HANDLE;
    VkDeviceMemory m_memory    = VK_NULL_HANDLE;
    VkDeviceSize   m_size      = 0;
    VkDeviceSize   m_allocSize = 0;
};

// A binary semaphore exportable to CUDA (cudaImportExternalSemaphore), used
// to order Vulkan<->CUDA access to an InteropBuffer.
class InteropSemaphore
{
public:
    void Create(VkDevice device);
    void Destroy(VkDevice device);

    VkSemaphore GetSemaphore() const { return m_semaphore; }
    void* GetHandle(VkDevice device) const;

private:
    VkSemaphore m_semaphore = VK_NULL_HANDLE;
};

} // namespace bhr::cuda
