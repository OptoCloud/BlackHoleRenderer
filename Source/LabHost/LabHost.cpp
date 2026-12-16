#include "LabHost/LabHost.h"

#include "Renderer/VkHelpers.h"

#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>

#include <array>
#include <stdexcept>

namespace bhr {

void LabHost::Transition(VkCommandBuffer cmd, VkImage image,
                         VkImageLayout oldL, VkImageLayout newL,
                         VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                         VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess)
{
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = srcStage;  b.srcAccessMask = srcAccess;
    b.dstStageMask = dstStage;  b.dstAccessMask = dstAccess;
    b.oldLayout = oldL;         b.newLayout = newL;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &dep);
}

void LabHost::InitHost(const char* title, int width, int height)
{
    WindowCreateInfo wi{};
    wi.width = width; wi.height = height;
    wi.title = title;
    m_window = std::make_unique<Window>(wi);

    m_context.Init(*m_window);
    m_device.Init(m_context);

    VmaAllocatorCreateInfo ai{};
    ai.physicalDevice   = m_device.GetPhysicalDevice();
    ai.device           = m_device.GetDevice();
    ai.instance         = m_context.GetInstance();
    ai.vulkanApiVersion = VK_API_VERSION_1_3;
    if (vmaCreateAllocator(&ai, &m_allocator) != VK_SUCCESS)
        throw std::runtime_error("vmaCreateAllocator failed");

    m_swapchain.Init(m_context, m_device, m_window->GetWidth(), m_window->GetHeight());
    m_frames.Init(m_device.GetDevice(), m_device.GetGraphicsQueueFamily());

    CreateStorageImage();
    InitImGui();
}

void LabHost::CreateStorageImage()
{
    auto ext = m_swapchain.GetExtent();
    m_storage.Create(m_allocator, m_device.GetDevice(), ext.width, ext.height,
                     VK_FORMAT_R16G16B16A16_SFLOAT,
                     VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                     VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    // Move to GENERAL once so the blit/upload transitions (which assume the
    // image is GENERAL between frames) have a valid starting layout.
    ImmediateSubmit([&](VkCommandBuffer cmd) {
        Transition(cmd, m_storage.GetImage(),
                   VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                   VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT);
    });
}

void LabHost::InitImGui()
{
    const std::array<VkDescriptorPoolSize, 1> sizes = {{{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 100}}};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    pi.maxSets = 100; pi.poolSizeCount = 1; pi.pPoolSizes = sizes.data();
    vkCreateDescriptorPool(m_device.GetDevice(), &pi, nullptr, &m_imguiPool);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();
    ImGui_ImplGlfw_InitForVulkan(m_window->GetHandle(), true);

    ImGui_ImplVulkan_InitInfo ii{};
    ii.Instance       = m_context.GetInstance();
    ii.PhysicalDevice = m_device.GetPhysicalDevice();
    ii.Device         = m_device.GetDevice();
    ii.QueueFamily    = m_device.GetGraphicsQueueFamily();
    ii.Queue          = m_device.GetGraphicsQueue();
    ii.DescriptorPool = m_imguiPool;
    ii.MinImageCount  = 2;
    ii.ImageCount     = 3;
    ii.UseDynamicRendering = true;
    VkFormat fmt = m_swapchain.GetFormat();
    ii.PipelineInfoMain.PipelineRenderingCreateInfo.sType =
        VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR;
    ii.PipelineInfoMain.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
    ii.PipelineInfoMain.PipelineRenderingCreateInfo.pColorAttachmentFormats = &fmt;
    ImGui_ImplVulkan_Init(&ii);
}

// Allocate a transient command buffer, record `fn`, submit and wait idle. Used for
// occasional work (layout init, uploads on an edit or resize, readbacks), so waiting
// is fine. Checked submit + wait (logs on failure, e.g. a device loss).
void LabHost::ImmediateSubmit(const std::function<void(VkCommandBuffer)>& fn)
{
    OneShot shot = BeginOneShot(m_device.GetDevice(), m_device.GetGraphicsQueue(),
                                m_device.GetGraphicsQueueFamily());
    fn(shot.cmd);
    EndOneShot(shot);
}

bool LabHost::BeginFrame()
{
    auto& f = m_frames.Current();
    VkDevice dev = m_device.GetDevice();
    vkWaitForFences(dev, 1, &f.inFlight, VK_TRUE, UINT64_MAX);

    if (m_pendingResize)
    {
        m_pendingResize = false;
        RecreateSwapchain();
        return false;
    }

    VkResult r = vkAcquireNextImageKHR(dev, m_swapchain.GetSwapchain(), UINT64_MAX,
                                       f.imageAvailable, VK_NULL_HANDLE, &m_imageIndex);
    if (r == VK_ERROR_OUT_OF_DATE_KHR)
    {
        RecreateSwapchain();
        return false;
    }

    vkResetFences(dev, 1, &f.inFlight);
    vkResetCommandBuffer(f.commandBuffer, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(f.commandBuffer, &bi);
    return true;
}

void LabHost::RecreateSwapchain()
{
    m_device.WaitIdle();
    m_swapchain.Recreate(m_context, m_device, m_window->GetWidth(), m_window->GetHeight());
    m_storage.Destroy(m_allocator, m_device.GetDevice());
    CreateStorageImage();
    OnSwapchainRecreated();
}

void LabHost::BlitToSwapchain()
{
    VkCommandBuffer cmd = m_frames.Current().commandBuffer;
    VkImage swap = m_swapchain.GetImage(m_imageIndex);
    VkImage src  = m_storage.GetImage();
    auto    sext = m_swapchain.GetExtent();

    Transition(cmd, src, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
               VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
               VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    Transition(cmd, swap, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
               VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
               VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);

    VkImageBlit2 region{VK_STRUCTURE_TYPE_IMAGE_BLIT_2};
    region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.srcSubresource.layerCount = 1;
    region.srcOffsets[1] = {static_cast<int32_t>(m_storage.GetWidth()), static_cast<int32_t>(m_storage.GetHeight()), 1};
    region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.dstSubresource.layerCount = 1;
    region.dstOffsets[1] = {static_cast<int32_t>(sext.width), static_cast<int32_t>(sext.height), 1};

    VkBlitImageInfo2 blit{VK_STRUCTURE_TYPE_BLIT_IMAGE_INFO_2};
    blit.srcImage = src;  blit.srcImageLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    blit.dstImage = swap; blit.dstImageLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    blit.regionCount = 1; blit.pRegions = &region; blit.filter = VK_FILTER_LINEAR;
    vkCmdBlitImage2(cmd, &blit);

    Transition(cmd, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
               VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
               VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT);
    Transition(cmd, swap, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
               VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
               VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
}

void LabHost::NewImGuiFrame()
{
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
}

void LabHost::RenderImGui()
{
    VkCommandBuffer cmd = m_frames.Current().commandBuffer;
    VkRenderingAttachmentInfo att{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    att.imageView   = m_swapchain.GetImageView(m_imageIndex);
    att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = {{0, 0}, m_swapchain.GetExtent()};
    ri.layerCount = 1; ri.colorAttachmentCount = 1; ri.pColorAttachments = &att;
    vkCmdBeginRendering(cmd, &ri);
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmd);
    vkCmdEndRendering(cmd);
}

void LabHost::EndFrame()
{
    auto& f = m_frames.Current();
    VkCommandBuffer cmd = f.commandBuffer;
    Transition(cmd, m_swapchain.GetImage(m_imageIndex),
               VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
               VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
               VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, 0);
    vkEndCommandBuffer(cmd);

    VkPipelineStageFlags wait = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.waitSemaphoreCount = 1;   si.pWaitSemaphores = &f.imageAvailable;
    si.pWaitDstStageMask = &wait;
    si.commandBufferCount = 1;   si.pCommandBuffers = &cmd;
    const VkSemaphore presentReady = m_swapchain.GetPresentSemaphore(m_imageIndex);
    si.signalSemaphoreCount = 1; si.pSignalSemaphores = &presentReady;
    vkQueueSubmit(m_device.GetGraphicsQueue(), 1, &si, f.inFlight);

    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1; pi.pWaitSemaphores = &presentReady;
    VkSwapchainKHR sc = m_swapchain.GetSwapchain();
    pi.swapchainCount = 1; pi.pSwapchains = &sc; pi.pImageIndices = &m_imageIndex;
    VkResult r = vkQueuePresentKHR(m_device.GetGraphicsQueue(), &pi);
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR || m_window->WasResized())
    {
        m_window->ResetResizedFlag();
        m_pendingResize = true;
    }
    m_frames.Advance();
}

void LabHost::ShutdownHost()
{
    m_device.WaitIdle();
    ImGui_ImplVulkan_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    if (m_imguiPool) vkDestroyDescriptorPool(m_device.GetDevice(), m_imguiPool, nullptr);
    m_storage.Destroy(m_allocator, m_device.GetDevice());
    m_frames.Shutdown(m_device.GetDevice());
    m_swapchain.Shutdown(m_device.GetDevice());
    if (m_allocator) vmaDestroyAllocator(m_allocator);
    m_device.Shutdown();
    m_context.Shutdown();
    m_window.reset();
}

} // namespace bhr
