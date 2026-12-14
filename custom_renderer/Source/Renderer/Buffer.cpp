#define VMA_IMPLEMENTATION
#include "Buffer.h"

#include <stdexcept>

namespace bhr {

void Buffer::Create(VmaAllocator allocator, const VkDeviceSize size,
                    const VkBufferUsageFlags usage, const VmaMemoryUsage memUsage)
{
    m_size = size;

    VkBufferCreateInfo bufferInfo{};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = size;
    bufferInfo.usage = usage;

    VmaAllocationCreateInfo allocInfo{};
    allocInfo.usage = memUsage;

    if (vmaCreateBuffer(allocator, &bufferInfo, &allocInfo, &m_buffer, &m_allocation, nullptr) != VK_SUCCESS)
        throw std::runtime_error("Failed to create buffer");
}

void Buffer::Destroy(VmaAllocator allocator)
{
    if (m_buffer != VK_NULL_HANDLE)
    {
        vmaDestroyBuffer(allocator, m_buffer, m_allocation);
        m_buffer = VK_NULL_HANDLE;
        m_allocation = VK_NULL_HANDLE;
    }
}

void* Buffer::Map(VmaAllocator allocator) const {
    void* data;
    vmaMapMemory(allocator, m_allocation, &data);
    return data;
}

void Buffer::Unmap(VmaAllocator allocator) const {
    vmaUnmapMemory(allocator, m_allocation);
}

} // namespace bhr
