#pragma once

#include "UI/GuiTexture.h"

#include <vk_mem_alloc.h>

#include <imgui.h>
#include <vulkan/vulkan.h>

#include <memory>
#include <string>
#include <vector>

struct GLFWwindow;

namespace bhr {

class Renderer;
class Cabin;
struct CabinPose;

class ImGuiBackend
{
public:
    ImGuiBackend();
    ~ImGuiBackend();

    void Init(GLFWwindow* window, Renderer& renderer);
    void Shutdown();

    // Starts a GUI frame. Rebuilds the style when the window moved to a monitor
    // with another content scale. `afterPlatform` (optional) runs once the window
    // backend has queued its own input and before ImGui::NewFrame consumes it, so
    // input added there (the headset pointer) comes last and wins.
    using FrameHook = void (*)(void* context);
    void NewFrame(FrameHook afterPlatform = nullptr, void* context = nullptr);

    void DrawCabin(const CabinPose& pose);
    static void Render(VkCommandBuffer cmd, VkImageView targetView, VkExtent2D extent);
    // Draws the frame that Render() just finished a second time, into another target
    // of the swapchain's format (the in-headset VR panel). clear = start from a
    // fully transparent image.
    static void RenderAgain(VkCommandBuffer cmd, VkImageView targetView, VkExtent2D extent, bool clear);

    // Loads an image file (png / jpg / exr / hdr) as a GUI texture. The texture
    // lives until Shutdown. Returns a texture with id 0 when the file is missing
    // or unreadable (logged).
    GuiTexture LoadTexture(const std::string& path);

    ImGuiBackend(const ImGuiBackend&) = delete;
    ImGuiBackend& operator=(const ImGuiBackend&) = delete;

private:
    void LoadFonts();

    // Mip-mapped (a 4K still shown in a small window must not shimmer), so it is
    // created here rather than through the single-level Image helper.
    struct OwnedTexture
    {
        VkImage         image = VK_NULL_HANDLE;
        VmaAllocation   allocation = VK_NULL_HANDLE;
        VkImageView     view = VK_NULL_HANDLE;
        VkDescriptorSet set = VK_NULL_HANDLE;
    };

    std::unique_ptr<Cabin> m_cabin;
    GLFWwindow*      m_window = nullptr;
    Renderer*        m_renderer = nullptr;
    VkDescriptorPool m_pool = VK_NULL_HANDLE;
    VkDevice         m_device = VK_NULL_HANDLE;
    VkSampler        m_sampler = VK_NULL_HANDLE;
    std::vector<OwnedTexture> m_textures;
    float            m_scale = 0.0f;
    bool             m_initialized = false;
};

} // namespace bhr
