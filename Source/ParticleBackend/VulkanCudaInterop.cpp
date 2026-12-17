#include "ParticleBackend/VulkanCudaInterop.h"
#include "Utils/Log.h"

#include <stdexcept>

namespace bhr::cuda {

namespace {

#if defined(_WIN32)
constexpr VkExternalMemoryHandleTypeFlagBits kMemoryHandleType =
    VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
constexpr VkExternalSemaphoreHandleTypeFlagBits kSemaphoreHandleType =
    VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT;
#else
constexpr VkExternalMemoryHandleTypeFlagBits kMemoryHandleType =
    VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
constexpr VkExternalSemaphoreHandleTypeFlagBits kSemaphoreHandleType =
    VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT;
#endif

uint32_t FindMemoryType(VkPhysicalDevice physicalDevice, uint32_t typeBits,
                         VkMemoryPropertyFlags wanted)
{
    VkPhysicalDeviceMemoryProperties memProps;
    vkGetPhysicalDeviceMemoryProperties(physicalDevice, &memProps);
    for (uint32_t i = 0; i < memProps.memoryTypeCount; ++i)
    {
        if ((typeBits & (1u << i)) && (memProps.memoryTypes[i].propertyFlags & wanted) == wanted)
            return i;
    }
    throw std::runtime_error("VulkanCudaInterop: no suitable exportable memory type found");
}

} // namespace

void InteropBuffer::Create(VkDevice device, VkPhysicalDevice physicalDevice, VkDeviceSize size,
                            VkBufferUsageFlags usage)
{
    VkExternalMemoryBufferCreateInfo extBufferInfo{};
    extBufferInfo.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO;
    extBufferInfo.handleTypes = kMemoryHandleType;

    VkBufferCreateInfo bufferInfo{};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.pNext = &extBufferInfo;
    bufferInfo.size  = size;
    bufferInfo.usage = usage;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    if (vkCreateBuffer(device, &bufferInfo, nullptr, &m_buffer) != VK_SUCCESS)
        throw std::runtime_error("VulkanCudaInterop: vkCreateBuffer failed");

    VkMemoryRequirements memReq;
    vkGetBufferMemoryRequirements(device, m_buffer, &memReq);

    // CUDA external-memory interop (OpaqueWin32 / OpaqueFd) requires a DEDICATED
    // allocation - the whole VkDeviceMemory must back exactly this one buffer.
    // Without it, cudaImportExternalMemory "succeeds" but the mapped device
    // pointer does not alias the buffer, so CUDA's writes never reach Vulkan and
    // the buffer reads as zeros (renders pure black). Must be paired with the
    // cudaExternalMemoryDedicated flag on the import side (CudaBackend.cpp).
    VkMemoryDedicatedAllocateInfo dedicatedInfo{};
    dedicatedInfo.sType  = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
    dedicatedInfo.buffer = m_buffer;

    VkExportMemoryAllocateInfo exportInfo{};
    exportInfo.sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO;
    exportInfo.pNext = &dedicatedInfo;
    exportInfo.handleTypes = kMemoryHandleType;

    VkMemoryAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocInfo.pNext = &exportInfo;
    allocInfo.allocationSize = memReq.size;
    allocInfo.memoryTypeIndex = FindMemoryType(physicalDevice, memReq.memoryTypeBits,
                                                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

    if (vkAllocateMemory(device, &allocInfo, nullptr, &m_memory) != VK_SUCCESS)
        throw std::runtime_error("VulkanCudaInterop: vkAllocateMemory (exportable) failed");

    if (vkBindBufferMemory(device, m_buffer, m_memory, 0) != VK_SUCCESS)
        throw std::runtime_error("VulkanCudaInterop: vkBindBufferMemory failed");

    m_size      = size;
    m_allocSize = memReq.size;   // CUDA import desc.size must be the ALLOCATION size
}

void InteropBuffer::Destroy(VkDevice device)
{
    if (m_buffer != VK_NULL_HANDLE) { vkDestroyBuffer(device, m_buffer, nullptr); m_buffer = VK_NULL_HANDLE; }
    if (m_memory != VK_NULL_HANDLE) { vkFreeMemory(device, m_memory, nullptr); m_memory = VK_NULL_HANDLE; }
    m_size = 0;
}

void* InteropBuffer::GetMemoryHandle(VkDevice device) const
{
#if defined(_WIN32)
    auto fn = reinterpret_cast<PFN_vkGetMemoryWin32HandleKHR>(
        vkGetDeviceProcAddr(device, "vkGetMemoryWin32HandleKHR"));
    if (!fn)
        throw std::runtime_error("VulkanCudaInterop: vkGetMemoryWin32HandleKHR not available");

    VkMemoryGetWin32HandleInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR;
    info.memory = m_memory;
    info.handleType = kMemoryHandleType;

    HANDLE handle = nullptr;
    if (fn(device, &info, &handle) != VK_SUCCESS)
        throw std::runtime_error("VulkanCudaInterop: vkGetMemoryWin32HandleKHR failed");
    return handle;
#else
    auto fn = reinterpret_cast<PFN_vkGetMemoryFdKHR>(
        vkGetDeviceProcAddr(device, "vkGetMemoryFdKHR"));
    if (!fn)
        throw std::runtime_error("VulkanCudaInterop: vkGetMemoryFdKHR not available");

    VkMemoryGetFdInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR;
    info.memory = m_memory;
    info.handleType = kMemoryHandleType;

    int fd = -1;
    if (fn(device, &info, &fd) != VK_SUCCESS)
        throw std::runtime_error("VulkanCudaInterop: vkGetMemoryFdKHR failed");
    return reinterpret_cast<void*>(static_cast<intptr_t>(fd));
#endif
}

void InteropSemaphore::Create(VkDevice device)
{
    VkExportSemaphoreCreateInfo exportInfo{};
    exportInfo.sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO;
    exportInfo.handleTypes = kSemaphoreHandleType;

    VkSemaphoreCreateInfo semInfo{};
    semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    semInfo.pNext = &exportInfo;

    if (vkCreateSemaphore(device, &semInfo, nullptr, &m_semaphore) != VK_SUCCESS)
        throw std::runtime_error("VulkanCudaInterop: vkCreateSemaphore (exportable) failed");
}

void InteropSemaphore::Destroy(VkDevice device)
{
    if (m_semaphore != VK_NULL_HANDLE)
    {
        vkDestroySemaphore(device, m_semaphore, nullptr);
        m_semaphore = VK_NULL_HANDLE;
    }
}

void* InteropSemaphore::GetHandle(VkDevice device) const
{
#if defined(_WIN32)
    auto fn = reinterpret_cast<PFN_vkGetSemaphoreWin32HandleKHR>(
        vkGetDeviceProcAddr(device, "vkGetSemaphoreWin32HandleKHR"));
    if (!fn)
        throw std::runtime_error("VulkanCudaInterop: vkGetSemaphoreWin32HandleKHR not available");

    VkSemaphoreGetWin32HandleInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_WIN32_HANDLE_INFO_KHR;
    info.semaphore = m_semaphore;
    info.handleType = kSemaphoreHandleType;

    HANDLE handle = nullptr;
    if (fn(device, &info, &handle) != VK_SUCCESS)
        throw std::runtime_error("VulkanCudaInterop: vkGetSemaphoreWin32HandleKHR failed");
    return handle;
#else
    auto fn = reinterpret_cast<PFN_vkGetSemaphoreFdKHR>(
        vkGetDeviceProcAddr(device, "vkGetSemaphoreFdKHR"));
    if (!fn)
        throw std::runtime_error("VulkanCudaInterop: vkGetSemaphoreFdKHR not available");

    VkSemaphoreGetFdInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR;
    info.semaphore = m_semaphore;
    info.handleType = kSemaphoreHandleType;

    int fd = -1;
    if (fn(device, &info, &fd) != VK_SUCCESS)
        throw std::runtime_error("VulkanCudaInterop: vkGetSemaphoreFdKHR failed");
    return reinterpret_cast<void*>(static_cast<intptr_t>(fd));
#endif
}

} // namespace bhr::cuda
