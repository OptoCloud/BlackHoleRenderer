#pragma once

// LabHost/LabHost.h - the window + Vulkan + ImGui harness the standalone labs (FlareLab,
// ParticleLab) share. It composes the Renderer's low-level wrappers (VulkanContext /
// Device / Swapchain / FrameResources / Image) WITHOUT the full Renderer, so its 8k-per-face sky
// cubemap is never allocated. A lab derives from it, fills the RGBA16F storage image each frame
// (left in GENERAL layout), and the host blits it to the swapchain with ImGui on top.
//
// Frame shape, as the lab's main loop drives it:
//     if (!BeginFrame()) continue;      // false: the swapchain was recreated
//     ... record into m_frames.Current().commandBuffer, or upload into m_storage ...
//     BlitToSwapchain();
//     NewImGuiFrame(); DrawUI(); ImGui::Render(); RenderImGui();
//     EndFrame();

#include "Platform/Window.h"
#include "Renderer/Device.h"
#include "Renderer/FrameResources.h"
#include "Renderer/Image.h"
#include "Renderer/Swapchain.h"
#include "Renderer/VulkanContext.h"

#include <vk_mem_alloc.h>

#include <cstdint>
#include <functional>
#include <memory>

namespace bhr {

class LabHost
{
public:
    virtual ~LabHost() = default;

protected:
    // Window (width x height), Vulkan device, VMA, swapchain, frames, the storage
    // image (GENERAL) and ImGui. Throws on failure.
    void InitHost(const char* title, int width, int height);
    // Waits for the device, then tears all of the above down. Lab resources first.
    void ShutdownHost();

    // Wait for this frame slot, acquire a swapchain image and begin its command
    // buffer. Returns false (nothing begun) when the swapchain had to be recreated.
    bool BeginFrame();
    // Storage image -> swapchain image (linear blit); leaves the swapchain image as a
    // colour attachment for RenderImGui and the storage image back in GENERAL.
    void BlitToSwapchain();
    void NewImGuiFrame();
    void RenderImGui();
    // Present, submit, and flag a resize when the swapchain is out of date.
    void EndFrame();

    // Record `fn` into a one-shot command buffer, submit it and wait.
    void ImmediateSubmit(const std::function<void(VkCommandBuffer)>& fn);

    // Sync2 layout transition of a single-mip, single-layer colour image.
    static void Transition(VkCommandBuffer cmd, VkImage image,
                           VkImageLayout oldL, VkImageLayout newL,
                           VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                           VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess);

    // Called after a swapchain recreate has rebuilt m_storage at the new extent.
    virtual void OnSwapchainRecreated() {}

    std::unique_ptr<Window> m_window;
    VulkanContext    m_context;
    Device           m_device;
    Swapchain        m_swapchain;
    FrameResources   m_frames;
    VmaAllocator     m_allocator = VK_NULL_HANDLE;
    Image            m_storage;               // RGBA16F, swapchain-sized, GENERAL between frames
    uint32_t         m_imageIndex = 0;
    bool             m_pendingResize = false;
    VkDescriptorPool m_imguiPool = VK_NULL_HANDLE;

private:
    void CreateStorageImage();
    void InitImGui();
    void RecreateSwapchain();
};

} // namespace bhr
