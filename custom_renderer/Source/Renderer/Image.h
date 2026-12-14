#pragma once

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.h>

namespace bhr {

class Image
{
public:
    Image() = default;
    ~Image() = default;

    void Create(VmaAllocator allocator, VkDevice device,
                uint32_t width, uint32_t height, VkFormat format,
                VkImageUsageFlags usage);
    void Destroy(VmaAllocator allocator, VkDevice device);

    VkImage     GetImage() const { return m_image; }
    VkImageView GetView() const { return m_view; }
    VkFormat    GetFormat() const { return m_format; }
    uint32_t    GetWidth() const { return m_width; }
    uint32_t    GetHeight() const { return m_height; }

private:
    VkImage       m_image      = VK_NULL_HANDLE;
    VkImageView   m_view       = VK_NULL_HANDLE;
    VmaAllocation m_allocation = VK_NULL_HANDLE;
    VkFormat      m_format     = VK_FORMAT_UNDEFINED;
    uint32_t      m_width      = 0;
    uint32_t      m_height     = 0;
};

} // namespace bhr
