#define VMA_IMPLEMENTATION
#include "Buffer.h"

#include "Renderer/VkCheck.h"
#include "Utils/Log.h"

#include <fmt/format.h>

#include <stdexcept>
#include <utility>

namespace bhr {

Buffer::~Buffer()
{
    if (m_buffer != VK_NULL_HANDLE)
        LOG_WARN("Buffer: {} bytes never released (leaked at destruction)", m_size);
}

Buffer::Buffer(Buffer&& other) noexcept
    : m_allocator(std::exchange(other.m_allocator, VK_NULL_HANDLE)),
      m_buffer(std::exchange(other.m_buffer, VK_NULL_HANDLE)),
      m_allocation(std::exchange(other.m_allocation, VK_NULL_HANDLE)),
      m_size(std::exchange(other.m_size, 0))
{
}

Buffer& Buffer::operator=(Buffer&& other) noexcept
{
    if (this != &other)
    {
        reset();
        m_allocator  = std::exchange(other.m_allocator, VK_NULL_HANDLE);
        m_buffer     = std::exchange(other.m_buffer, VK_NULL_HANDLE);
        m_allocation = std::exchange(other.m_allocation, VK_NULL_HANDLE);
        m_size       = std::exchange(other.m_size, 0);
    }
    return *this;
}

void Buffer::Create(VmaAllocator allocator, const VkDeviceSize size,
                    const VkBufferUsageFlags usage, const VmaMemoryUsage memUsage)
{
    m_size = size;
    m_allocator = allocator;

    VkBufferCreateInfo bufferInfo{};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = size;
    bufferInfo.usage = usage;

    VmaAllocationCreateInfo allocInfo{};
    allocInfo.usage = memUsage;

    if (vmaCreateBuffer(allocator, &bufferInfo, &allocInfo, &m_buffer, &m_allocation, nullptr) != VK_SUCCESS)
        throw std::runtime_error("Failed to create buffer");
}

void Buffer::Destroy(VmaAllocator /*allocator: the one it was created with*/)
{
    reset();
}

void Buffer::reset() noexcept
{
    if (m_buffer != VK_NULL_HANDLE)
    {
        vmaDestroyBuffer(m_allocator, m_buffer, m_allocation);
        m_buffer = VK_NULL_HANDLE;
        m_allocation = VK_NULL_HANDLE;
    }
}

// Host-visible memory need not be coherent (VMA may pick a cached, non-coherent type for
// CPU_TO_GPU or GPU_TO_CPU). Map invalidates, so the host sees what the device wrote; Unmap
// flushes, so the device sees what the host wrote. Both are no-ops on coherent memory.
void* Buffer::Map(VmaAllocator allocator) const {
    void* data = nullptr;
    const VkResult r = vmaMapMemory(allocator, m_allocation, &data);
    if (r != VK_SUCCESS || data == nullptr)
        throw std::runtime_error(fmt::format("Buffer: vmaMapMemory failed ({}, {} bytes)",
                                             VkResultName(r), m_size));
    vmaInvalidateAllocation(allocator, m_allocation, 0, VK_WHOLE_SIZE);
    return data;
}

void Buffer::Unmap(VmaAllocator allocator) const {
    vmaFlushAllocation(allocator, m_allocation, 0, VK_WHOLE_SIZE);
    vmaUnmapMemory(allocator, m_allocation);
}

} // namespace bhr
