#pragma once

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.h>

namespace bhr {

// A VMA buffer, owned alone: move-only (a moved-from Buffer is empty), released by
// Destroy/reset or by a move-assignment over it. The owner releases it explicitly while the
// allocator lives; the destructor only logs a buffer that was never released (it does not
// touch the allocator, which may be gone by then).
class Buffer
{
public:
    Buffer() = default;
    ~Buffer();

    Buffer(const Buffer&)            = delete;
    Buffer& operator=(const Buffer&) = delete;
    Buffer(Buffer&& other) noexcept;
    Buffer& operator=(Buffer&& other) noexcept;

    void Create(VmaAllocator allocator, VkDeviceSize size,
                VkBufferUsageFlags usage, VmaMemoryUsage memUsage);
    // Release the buffer (no-op when empty). Same as reset(); the allocator is the one it
    // was created with.
    void Destroy(VmaAllocator allocator);
    void reset() noexcept;

    // Map throws if the memory cannot be mapped and invalidates it (device writes visible);
    // Unmap flushes it (host writes visible to the device), so callers need no Flush.
    void* Map(VmaAllocator allocator) const;
    void  Unmap(VmaAllocator allocator) const;
    // For memory that stays mapped: Flush after host writes, Invalidate before host reads.
    void  Flush(VmaAllocator allocator) const { vmaFlushAllocation(allocator, m_allocation, 0, VK_WHOLE_SIZE); }
    void  Invalidate(VmaAllocator allocator) const { vmaInvalidateAllocation(allocator, m_allocation, 0, VK_WHOLE_SIZE); }

    VkBuffer     GetBuffer() const { return m_buffer; }
    VkDeviceSize GetSize() const { return m_size; }

private:
    VmaAllocator   m_allocator  = VK_NULL_HANDLE;
    VkBuffer       m_buffer     = VK_NULL_HANDLE;
    VmaAllocation  m_allocation = VK_NULL_HANDLE;
    VkDeviceSize   m_size       = 0;
};

} // namespace bhr
