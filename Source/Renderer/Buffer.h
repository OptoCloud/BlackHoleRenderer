#pragma once

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.h>

namespace bhr {

class Buffer
{
public:
    Buffer() = default;
    ~Buffer() = default;

    void Create(VmaAllocator allocator, VkDeviceSize size,
                VkBufferUsageFlags usage, VmaMemoryUsage memUsage);
    void Destroy(VmaAllocator allocator);

    void* Map(VmaAllocator allocator) const;
    void  Unmap(VmaAllocator allocator) const;
    void  Flush(VmaAllocator allocator) const { vmaFlushAllocation(allocator, m_allocation, 0, VK_WHOLE_SIZE); }

    VkBuffer     GetBuffer() const { return m_buffer; }
    VkDeviceSize GetSize() const { return m_size; }

private:
    VkBuffer       m_buffer     = VK_NULL_HANDLE;
    VmaAllocation  m_allocation = VK_NULL_HANDLE;
    VkDeviceSize   m_size       = 0;
};

} // namespace bhr
