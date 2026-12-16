#pragma once

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.h>

namespace bhr {

// A VMA 2D image and its view, owned alone: move-only (a moved-from Image is empty),
// released by Destroy/reset or by a move-assignment over it. The owner releases it
// explicitly while the device lives; the destructor only logs an image that was never
// released (it does not touch the device, which may be gone by then).
class Image
{
public:
    Image() = default;
    ~Image();

    Image(const Image&)            = delete;
    Image& operator=(const Image&) = delete;
    Image(Image&& other) noexcept;
    Image& operator=(Image&& other) noexcept;

    void Create(VmaAllocator allocator, VkDevice device,
                uint32_t width, uint32_t height, VkFormat format,
                VkImageUsageFlags usage);
    // Release the view and the image (no-op when empty). Same as reset(); the allocator and
    // device are the ones it was created with.
    void Destroy(VmaAllocator allocator, VkDevice device);
    void reset() noexcept;

    VkImage     GetImage() const { return m_image; }
    VkImageView GetView() const { return m_view; }
    VkFormat    GetFormat() const { return m_format; }
    uint32_t    GetWidth() const { return m_width; }
    uint32_t    GetHeight() const { return m_height; }

private:
    VmaAllocator  m_allocator  = VK_NULL_HANDLE;
    VkDevice      m_device     = VK_NULL_HANDLE;
    VkImage       m_image      = VK_NULL_HANDLE;
    VkImageView   m_view       = VK_NULL_HANDLE;
    VmaAllocation m_allocation = VK_NULL_HANDLE;
    VkFormat      m_format     = VK_FORMAT_UNDEFINED;
    uint32_t      m_width      = 0;
    uint32_t      m_height     = 0;
};

} // namespace bhr
