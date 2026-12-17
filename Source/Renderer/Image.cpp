#include "Image.h"

#include "Utils/Log.h"

#include <stdexcept>
#include <utility>

namespace bhr {

Image::~Image()
{
    if (m_image != VK_NULL_HANDLE || m_view != VK_NULL_HANDLE)
        LOG_WARN("Image: {}x{} never released (leaked at destruction)", m_width, m_height);
}

Image::Image(Image&& other) noexcept
    : m_allocator(std::exchange(other.m_allocator, VK_NULL_HANDLE)),
      m_device(std::exchange(other.m_device, VK_NULL_HANDLE)),
      m_image(std::exchange(other.m_image, VK_NULL_HANDLE)),
      m_view(std::exchange(other.m_view, VK_NULL_HANDLE)),
      m_allocation(std::exchange(other.m_allocation, VK_NULL_HANDLE)),
      m_format(std::exchange(other.m_format, VK_FORMAT_UNDEFINED)),
      m_width(std::exchange(other.m_width, 0u)),
      m_height(std::exchange(other.m_height, 0u))
{
}

Image& Image::operator=(Image&& other) noexcept
{
    if (this != &other)
    {
        reset();
        m_allocator  = std::exchange(other.m_allocator, VK_NULL_HANDLE);
        m_device     = std::exchange(other.m_device, VK_NULL_HANDLE);
        m_image      = std::exchange(other.m_image, VK_NULL_HANDLE);
        m_view       = std::exchange(other.m_view, VK_NULL_HANDLE);
        m_allocation = std::exchange(other.m_allocation, VK_NULL_HANDLE);
        m_format     = std::exchange(other.m_format, VK_FORMAT_UNDEFINED);
        m_width      = std::exchange(other.m_width, 0u);
        m_height     = std::exchange(other.m_height, 0u);
    }
    return *this;
}

void Image::Create(VmaAllocator allocator, VkDevice device,
                   uint32_t width, uint32_t height, VkFormat format,
                   VkImageUsageFlags usage)
{
    m_allocator = allocator;
    m_device = device;
    m_width = width;
    m_height = height;
    m_format = format;

    VkImageCreateInfo imageInfo{};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = format;
    imageInfo.extent = {width, height, 1};
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = usage;

    VmaAllocationCreateInfo allocInfo{};
    allocInfo.usage = VMA_MEMORY_USAGE_GPU_ONLY;

    if (vmaCreateImage(allocator, &imageInfo, &allocInfo, &m_image, &m_allocation, nullptr) != VK_SUCCESS)
        throw std::runtime_error("Failed to create image");

    VkImageViewCreateInfo viewInfo{};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = m_image;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = format;
    viewInfo.subresourceRange.aspectMask = format == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    viewInfo.subresourceRange.levelCount = 1;
    viewInfo.subresourceRange.layerCount = 1;

    if (vkCreateImageView(device, &viewInfo, nullptr, &m_view) != VK_SUCCESS)
        throw std::runtime_error("Failed to create image view");
}

void Image::Destroy(VmaAllocator /*allocator*/, VkDevice /*device: the ones it was created with*/)
{
    reset();
}

void Image::reset() noexcept
{
    if (m_view != VK_NULL_HANDLE)
    {
        vkDestroyImageView(m_device, m_view, nullptr);
        m_view = VK_NULL_HANDLE;
    }
    if (m_image != VK_NULL_HANDLE)
    {
        vmaDestroyImage(m_allocator, m_image, m_allocation);
        m_image = VK_NULL_HANDLE;
        m_allocation = VK_NULL_HANDLE;
    }
}

} // namespace bhr
