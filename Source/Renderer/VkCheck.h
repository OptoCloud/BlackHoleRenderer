#pragma once

#include <vulkan/vulkan.h>

#include <stdexcept>
#include <string>

namespace bhr {

// Decode a VkResult to a short human-readable name for error messages.
// Not exhaustive - covers the common failure modes.
inline const char* VkResultName(VkResult r)
{
    switch (r)
    {
        case VK_SUCCESS:                        return "VK_SUCCESS";
        case VK_NOT_READY:                      return "VK_NOT_READY";
        case VK_TIMEOUT:                        return "VK_TIMEOUT";
        case VK_EVENT_SET:                      return "VK_EVENT_SET";
        case VK_EVENT_RESET:                    return "VK_EVENT_RESET";
        case VK_INCOMPLETE:                     return "VK_INCOMPLETE";
        case VK_ERROR_OUT_OF_HOST_MEMORY:       return "VK_ERROR_OUT_OF_HOST_MEMORY";
        case VK_ERROR_OUT_OF_DEVICE_MEMORY:     return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
        case VK_ERROR_INITIALIZATION_FAILED:    return "VK_ERROR_INITIALIZATION_FAILED";
        case VK_ERROR_DEVICE_LOST:              return "VK_ERROR_DEVICE_LOST";
        case VK_ERROR_MEMORY_MAP_FAILED:        return "VK_ERROR_MEMORY_MAP_FAILED";
        case VK_ERROR_LAYER_NOT_PRESENT:        return "VK_ERROR_LAYER_NOT_PRESENT";
        case VK_ERROR_EXTENSION_NOT_PRESENT:    return "VK_ERROR_EXTENSION_NOT_PRESENT";
        case VK_ERROR_FEATURE_NOT_PRESENT:      return "VK_ERROR_FEATURE_NOT_PRESENT";
        case VK_ERROR_INCOMPATIBLE_DRIVER:      return "VK_ERROR_INCOMPATIBLE_DRIVER";
        case VK_ERROR_TOO_MANY_OBJECTS:         return "VK_ERROR_TOO_MANY_OBJECTS";
        case VK_ERROR_FORMAT_NOT_SUPPORTED:     return "VK_ERROR_FORMAT_NOT_SUPPORTED";
        case VK_ERROR_FRAGMENTED_POOL:          return "VK_ERROR_FRAGMENTED_POOL";
        case VK_ERROR_OUT_OF_POOL_MEMORY:       return "VK_ERROR_OUT_OF_POOL_MEMORY";
        case VK_ERROR_OUT_OF_DATE_KHR:          return "VK_ERROR_OUT_OF_DATE_KHR";
        case VK_SUBOPTIMAL_KHR:                 return "VK_SUBOPTIMAL_KHR";
        case VK_ERROR_SURFACE_LOST_KHR:         return "VK_ERROR_SURFACE_LOST_KHR";
        default:                                 return "VK_UNKNOWN";
    }
}

// What a frame does with the result of vkAcquireNextImageKHR or vkQueuePresentKHR.
enum class FrameResultAction : unsigned char
{
    Proceed,    // the image is acquired (or presented): carry on
    Recreate,   // the swapchain no longer matches the surface: recreate it, skip the frame
    Fatal,      // surface or device lost, out of memory: nothing later can recover
};

// Acquire: SUBOPTIMAL still returns an image and signals the semaphore, so the frame goes
// on (the present that follows reports it again and the swapchain is recreated then).
// With an infinite timeout TIMEOUT and NOT_READY cannot occur; they are failures here.
constexpr FrameResultAction ClassifyAcquire(VkResult r)
{
    switch (r)
    {
        case VK_SUCCESS:
        case VK_SUBOPTIMAL_KHR:          return FrameResultAction::Proceed;
        case VK_ERROR_OUT_OF_DATE_KHR:   return FrameResultAction::Recreate;
        default:                         return FrameResultAction::Fatal;
    }
}

// Present: SUBOPTIMAL and OUT_OF_DATE both recreate the swapchain before the next frame.
constexpr FrameResultAction ClassifyPresent(VkResult r)
{
    switch (r)
    {
        case VK_SUCCESS:                 return FrameResultAction::Proceed;
        case VK_SUBOPTIMAL_KHR:
        case VK_ERROR_OUT_OF_DATE_KHR:   return FrameResultAction::Recreate;
        default:                         return FrameResultAction::Fatal;
    }
}

[[noreturn]] inline void VkCheckFail(const char* expr, VkResult r, const char* file, int line)
{
    std::string msg = std::string("Vulkan call failed: ") + expr
        + " -> " + VkResultName(r)
        + " at " + file + ":" + std::to_string(line);
    throw std::runtime_error(msg);
}

} // namespace bhr

// Wrap a VkResult-returning call. On failure, throws a std::runtime_error
// whose message includes the call site and the result code.
//
//   VK_CHECK(vkCreateDescriptorSetLayout(device, &info, nullptr, &layout));
//
// Returning results are ignored. Use the raw call site if you need the value.
#define VK_CHECK(expr) do {                                     \
    VkResult _vk_r = (expr);                                    \
    if (_vk_r != VK_SUCCESS)                                    \
        ::bhr::VkCheckFail(#expr, _vk_r, __FILE__, __LINE__);   \
} while (0)
