#include "Renderer.h"
#include "Platform/Window.h"
#include "Utils/Log.h"
#include "Renderer/VkCheck.h"
#include "Renderer/VkHelpers.h"


#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace bhr {

Renderer::Renderer() = default;

Renderer::~Renderer()
{
    Shutdown();
}

void Renderer::Init(Window& window, const InitOptions& options)
{
    m_renderExtentOverride = (options.renderExtent.width != 0 && options.renderExtent.height != 0)
                           ? options.renderExtent : VkExtent2D{0, 0};

    m_window = &window;

    m_context.Init(window, options.instanceExtensions);
    m_device.Init(m_context, options.deviceExtensions);
    m_swapchain.SetVSync(options.vsync);

    VmaAllocatorCreateInfo allocatorInfo{};
    allocatorInfo.physicalDevice = m_device.GetPhysicalDevice();
    allocatorInfo.device = m_device.GetDevice();
    allocatorInfo.instance = m_context.GetInstance();
    allocatorInfo.vulkanApiVersion = VK_API_VERSION_1_3;
    allocatorInfo.flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;   // buffers shaders read by address

    if (vmaCreateAllocator(&allocatorInfo, &m_allocator) != VK_SUCCESS)
        throw std::runtime_error("Failed to create VMA allocator");

    m_swapchain.Init(m_context, m_device, window.GetWidth(), window.GetHeight());
    m_uiFormat = m_swapchain.GetFormat();   // the GUI's format for the run (Swapchain::kSdr8)
    m_frameResources.Init(m_device.GetDevice(), m_device.GetGraphicsQueueFamily());
    // Initial pool. Grows 2x on demand, so this is just a hint - it's
    // better to slightly over-estimate so steady-state doesn't thrash.
    m_descriptorAllocator.Init(m_device.GetDevice(), 32);
    m_pipelineCache.Init(m_device.GetDevice(), "pipeline_cache.bin");
    m_timestamps.Init(m_device.GetDevice(), m_device.GetPhysicalDevice());
    if (options.onReadyToPresent)
        options.onReadyToPresent();

    InitStorageImage();

    LOG_INFO("Renderer initialized");
}

void Renderer::Shutdown()
{
    if (m_device.GetDevice() == VK_NULL_HANDLE) return;

    m_device.WaitIdle();

    m_display.Destroy(m_device.GetDevice(), m_allocator);
    m_encode.reset();
    m_storageImage.Destroy(m_allocator, m_device.GetDevice());
    m_timestamps.Shutdown(m_device.GetDevice());
    m_pipelineCache.Shutdown(m_device.GetDevice());
    m_descriptorAllocator.Shutdown(m_device.GetDevice());
    m_frameResources.Shutdown(m_device.GetDevice());
    m_swapchain.Shutdown(m_device.GetDevice());

    if (m_allocator)
    {
        vmaDestroyAllocator(m_allocator);
        m_allocator = VK_NULL_HANDLE;
    }

    m_device.Shutdown();
    m_context.Shutdown();
}

void Renderer::InitStorageImage()
{
    auto device = m_device.GetDevice();
    auto extent = GetRenderExtent();

    // Storage image for compute output
    m_storageImage.Create(m_allocator, device,
                          extent.width, extent.height,
                          VK_FORMAT_R16G16B16A16_SFLOAT,
                          VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    ++m_storageGeneration;

    m_display.Create(device, &m_pipelineCache);
    m_display.Bind(device, m_allocator, m_descriptorAllocator, m_storageImage.GetView(), extent);

    LOG_INFO("Storage image created ({}x{})", extent.width, extent.height);
}

void Renderer::TransitionImage(VkCommandBuffer cmd, VkImage image,
                                VkImageLayout oldLayout, VkImageLayout newLayout,
                                VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                                VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess)
{
    CmdImageBarrier(cmd, image, oldLayout, newLayout, srcStage, srcAccess, dstStage, dstAccess);
}

void Renderer::WaitQueueIdle()
{
    vkQueueWaitIdle(m_device.GetGraphicsQueue());
}

// Record into a one-shot command buffer, submit it and wait for it. Every Vulkan result is
// checked: after a device loss (a driver reset during a capture) this returns false and
// the caller must not treat the staging memory as an image.
bool Renderer::SubmitImmediate(const std::function<void(VkCommandBuffer)>& record)
{
    OneShot shot = BeginOneShot(m_device.GetDevice(), m_device.GetGraphicsQueue(), m_device.GetGraphicsQueueFamily());
    record(shot.cmd);
    return EndOneShot(shot);
}

// Copy a GENERAL-layout storage image to host memory: `elems` values of T per pixel.
// `pre` (optional) records compute work into the same command buffer first. Returns an
// empty vector if the GPU work failed.
template<class T>
std::vector<T> Renderer::ReadbackImage(VkImage image, uint32_t w, uint32_t h, uint32_t elems,
                                       const std::function<void(VkCommandBuffer)>& pre)
{
    vkDeviceWaitIdle(m_device.GetDevice());

    const VkDeviceSize bytes = static_cast<VkDeviceSize>(w) * h * elems * sizeof(T);
    Buffer staging;
    staging.Create(m_allocator, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VMA_MEMORY_USAGE_GPU_TO_CPU);

    const bool ok = SubmitImmediate([&](VkCommandBuffer cmd) {
        if (pre)
            pre(cmd);   // compute writes into the image (GENERAL)
        TransitionImage(cmd, image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        VkBufferImageCopy region{};
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.layerCount = 1;
        region.imageExtent = {w, h, 1};
        vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, staging.GetBuffer(), 1, &region);
        TransitionImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                        VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT);
    });

    std::vector<T> pixels;
    if (ok)
    {
        const T* src = static_cast<const T*>(staging.Map(m_allocator));
        pixels.assign(src, src + static_cast<size_t>(w) * h * elems);
        staging.Unmap(m_allocator);
    }
    staging.Destroy(m_allocator);
    return pixels;
}

bool Renderer::ReadbackImages(uint32_t w, uint32_t h, const std::vector<ImageReadback>& images)
{
    if (images.empty()) return true;
    vkDeviceWaitIdle(m_device.GetDevice());

    const VkDeviceSize pixels = static_cast<VkDeviceSize>(w) * h;
    std::vector<VkDeviceSize> offsets;
    VkDeviceSize total = 0;
    for (const ImageReadback& r : images)
    {
        offsets.push_back(total);
        total += (pixels * r.bytesPerPixel + 255) & ~VkDeviceSize(255);
    }
    Buffer staging;
    staging.Create(m_allocator, total, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VMA_MEMORY_USAGE_GPU_TO_CPU);

    const bool ok = SubmitImmediate([&](VkCommandBuffer cmd) {
        for (size_t i = 0; i < images.size(); ++i)
        {
            VkImage image = images[i].image;
            TransitionImage(cmd, image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
            VkBufferImageCopy region{};
            region.bufferOffset = offsets[i];
            region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            region.imageSubresource.layerCount = 1;
            region.imageExtent = {w, h, 1};
            vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, staging.GetBuffer(), 1, &region);
            TransitionImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT);
        }
    });

    if (ok)
    {
        const auto* src = static_cast<const uint8_t*>(staging.Map(m_allocator));
        for (size_t i = 0; i < images.size(); ++i)
            std::memcpy(images[i].dst, src + offsets[i], static_cast<size_t>(pixels * images[i].bytesPerPixel));
        staging.Unmap(m_allocator);
    }
    staging.Destroy(m_allocator);
    return ok;
}

std::vector<uint16_t> Renderer::ReadbackStorageImageRGBA16F(uint32_t& outWidth, uint32_t& outHeight)
{
    outWidth  = m_storageImage.GetWidth();
    outHeight = m_storageImage.GetHeight();
    return ReadbackImage<uint16_t>(m_storageImage.GetImage(), outWidth, outHeight, 4, {});
}

std::vector<uint16_t> Renderer::ReadbackImageRGBA16F(VkImage image, uint32_t w, uint32_t h)
{
    return ReadbackImage<uint16_t>(image, w, h, 4, {});
}

std::vector<uint16_t> Renderer::RenderAndReadbackRGBA16F(VkImage image, uint32_t w, uint32_t h,
                                                         const std::function<void(VkCommandBuffer)>& render)
{
    return ReadbackImage<uint16_t>(image, w, h, 4, render);
}

std::vector<uint32_t> Renderer::ReadbackImageR32(VkImage image, uint32_t w, uint32_t h)
{
    return ReadbackImage<uint32_t>(image, w, h, 1, {});
}

void Renderer::UploadStorageImageRGBA16F(const uint16_t* halfRGBA, uint32_t w, uint32_t h)
{
    vkDeviceWaitIdle(m_device.GetDevice());

    const VkDeviceSize bytes = static_cast<VkDeviceSize>(w) * h * 8;
    Buffer staging;
    staging.Create(m_allocator, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_MEMORY_USAGE_CPU_ONLY);
    void* mapped = staging.Map(m_allocator);
    std::memcpy(mapped, halfRGBA, bytes);
    staging.Unmap(m_allocator);

    const VkImage image = m_storageImage.GetImage();
    const bool ok = SubmitImmediate([&](VkCommandBuffer cmd) {
        // Display image is GENERAL between frames (BlitToSwapchain restores it).
        TransitionImage(cmd, image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        VkBufferImageCopy region{};
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.layerCount = 1;
        region.imageExtent = {w, h, 1};
        vkCmdCopyBufferToImage(cmd, staging.GetBuffer(), image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        TransitionImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                        VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT);
    });
    if (!ok)
        LOG_WARN("UploadStorageImageRGBA16F: the upload failed; the display image is stale");
    staging.Destroy(m_allocator);
}

bool Renderer::SetRenderExtent(VkExtent2D extent)
{
    if (extent.width == 0 || extent.height == 0)
        extent = {0, 0};
    const VkExtent2D before = GetRenderExtent();
    m_renderExtentOverride = extent;
    const VkExtent2D after = GetRenderExtent();
    if (before.width == after.width && before.height == after.height)
        return false;
    vkDeviceWaitIdle(m_device.GetDevice());
    RecreateStorageImage();
    return true;
}

void Renderer::RecreateStorageImage()
{
    // Before Init has made it (the start-up screen presents earlier) there is no storage
    // image to replace; InitStorageImage creates it at the then-current size.
    if (m_storageImage.GetImage() == VK_NULL_HANDLE)
        return;
    auto device = m_device.GetDevice();
    auto extent = GetRenderExtent();

    // An offscreen render keeps its image when only the window changed size.
    if (m_storageImage.GetImage() != VK_NULL_HANDLE
        && m_storageImage.GetWidth() == extent.width && m_storageImage.GetHeight() == extent.height
        && HasRenderExtentOverride())
        return;

    // Frames in flight may still read or write it: wait here rather than rely on every
    // caller (Swapchain::Recreate happens to wait today; SetRenderExtent does it too).
    VK_CHECK(vkDeviceWaitIdle(device));
    m_storageImage.Destroy(m_allocator, device);
    m_storageImage.Create(m_allocator, device,
                          extent.width, extent.height,
                          VK_FORMAT_R16G16B16A16_SFLOAT,
                          VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);

    ++m_storageGeneration;   // the passes writing it rebind (SkyTracePass)

    m_display.Bind(device, m_allocator, m_descriptorAllocator, m_storageImage.GetView(), extent);

    LOG_INFO("Storage image recreated ({}x{})", extent.width, extent.height);
}

namespace {

// A frame slot's fence: a lost device fails here instead of looping on dead frames.
void WaitFrameFence(VkDevice device, VkFence fence)
{
    VK_CHECK(vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX));
}

// The slot is free (its fence waited): reset the fence and start recording its commands.
void BeginFrameCommands(VkDevice device, const PerFrameData& frame)
{
    VK_CHECK(vkResetFences(device, 1, &frame.inFlight));
    VK_CHECK(vkResetCommandBuffer(frame.commandBuffer, 0));
    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK(vkBeginCommandBuffer(frame.commandBuffer, &beginInfo));
}

} // namespace

bool Renderer::BeginFrame()
{
    m_resizedThisFrame = false;
    auto& frame = m_frameResources.Current();
    auto device = m_device.GetDevice();

    WaitFrameFence(device, frame.inFlight);

    // Apply any deferred resize now that the GPU is done with this slot's work.
    if (m_pendingResize)
    {
        m_pendingResize = m_pendingOutput = false;
        RecreateSwapchain();
        RecreateStorageImage();
        m_resizedThisFrame = true;
        return false;
    }
    // A new output mode: same size, so nothing sized from the extent changes.
    if (m_pendingOutput)
    {
        m_pendingOutput = false;
        RecreateSwapchain();
        return false;
    }

    // Read previous frame's GPU timestamps
    m_timestamps.ReadResults(device, m_frameResources.FrameIndex());

    auto result = vkAcquireNextImageKHR(device, m_swapchain.GetSwapchain(),
                                         UINT64_MAX, frame.imageAvailable,
                                         VK_NULL_HANDLE, &m_imageIndex);

    switch (ClassifyAcquire(result))
    {
        case FrameResultAction::Proceed:
            break;
        case FrameResultAction::Recreate:
            RecreateSwapchain();
            RecreateStorageImage();
            m_resizedThisFrame = true;
            return false;
        case FrameResultAction::Fatal:
            // SURFACE_LOST, DEVICE_LOST, out of memory: the semaphore is not signalled and
            // nothing later can draw. Fail loudly instead of recording into a dead frame.
            LOG_ERROR("vkAcquireNextImageKHR failed: {}", VkResultName(result));
            throw std::runtime_error(std::string("vkAcquireNextImageKHR failed: ") + VkResultName(result));
    }

    BeginFrameCommands(device, frame);

    m_timestamps.Reset(frame.commandBuffer, m_frameResources.FrameIndex());
    if (OutputIsDeep())
        m_encode.BeginFrame(frame.commandBuffer);   // UI layer cleared, compose image a blit target

    return true;
}

void Renderer::EndFrame()
{
    auto& frame = m_frameResources.Current();
    auto cmd = frame.commandBuffer;

    if (OutputIsDeep())
        EncodeOutput(cmd);   // compose + UI layer -> the swapchain image (COLOR_ATTACHMENT_OPTIMAL)
    m_timestamps.WriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, "FrameEnd");

    TransitionImage(cmd, m_swapchain.GetImage(m_imageIndex),
                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, 0);

    VK_CHECK(vkEndCommandBuffer(cmd));

    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;

    VkSubmitInfo submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.waitSemaphoreCount = 1;
    submitInfo.pWaitSemaphores = &frame.imageAvailable;
    submitInfo.pWaitDstStageMask = &waitStage;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &cmd;
    const VkSemaphore presentReady = m_swapchain.GetPresentSemaphore(m_imageIndex);
    submitInfo.signalSemaphoreCount = 1;
    submitInfo.pSignalSemaphores = &presentReady;

    // A lost device must not pass silently: every later frame would "render" into
    // a dead GPU and captures would save whatever half-written memory survived. The
    // usual cause here is one compute dispatch outliving the OS GPU watchdog (TDR).
    const VkResult submitResult = vkQueueSubmit(m_device.GetGraphicsQueue(), 1, &submitInfo, frame.inFlight);
    if (submitResult != VK_SUCCESS)
    {
        LOG_ERROR("vkQueueSubmit failed (VkResult {}){}", static_cast<int>(submitResult),
                  submitResult == VK_ERROR_DEVICE_LOST
                      ? ": DEVICE LOST, most likely a GPU watchdog timeout (TDR) on a long compute dispatch"
                      : "");
        throw std::runtime_error("vkQueueSubmit failed; see log");
    }

    VkPresentInfoKHR presentInfo{};
    presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores = &presentReady;
    auto swapchain = m_swapchain.GetSwapchain();
    presentInfo.swapchainCount = 1;
    presentInfo.pSwapchains = &swapchain;
    presentInfo.pImageIndices = &m_imageIndex;

    const VkResult result = vkQueuePresentKHR(m_device.GetGraphicsQueue(), &presentInfo);
    const FrameResultAction action = ClassifyPresent(result);
    if (action == FrameResultAction::Fatal)
    {
        LOG_ERROR("vkQueuePresentKHR failed: {}", VkResultName(result));
        throw std::runtime_error(std::string("vkQueuePresentKHR failed: ") + VkResultName(result));
    }

    if (action == FrameResultAction::Recreate || m_window->WasResized())
    {
        m_window->ResetResizedFlag();
        m_pendingResize = true;  // defer to next BeginFrame after fence wait
    }

    m_frameResources.Advance();
}

bool Renderer::BeginComputeFrame()
{
    auto& frame = m_frameResources.Current();
    auto device = m_device.GetDevice();
    WaitFrameFence(device, frame.inFlight);
    if (m_pendingResize)
        return false;   // the next BeginFrame (window visible again) applies it
    m_timestamps.ReadResults(device, m_frameResources.FrameIndex());
    BeginFrameCommands(device, frame);
    m_timestamps.Reset(frame.commandBuffer, m_frameResources.FrameIndex());
    return true;
}

void Renderer::EndComputeFrame()
{
    auto& frame = m_frameResources.Current();
    auto cmd = frame.commandBuffer;
    m_timestamps.WriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, "FrameEnd");
    VK_CHECK(vkEndCommandBuffer(cmd));

    VkSubmitInfo submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &cmd;
    const VkResult submitResult = vkQueueSubmit(m_device.GetGraphicsQueue(), 1, &submitInfo, frame.inFlight);
    if (submitResult != VK_SUCCESS)
    {
        LOG_ERROR("vkQueueSubmit (compute frame) failed (VkResult {})", static_cast<int>(submitResult));
        throw std::runtime_error("vkQueueSubmit failed; see log");
    }
    m_frameResources.Advance();
}

VkCommandBuffer Renderer::GetCurrentCmd() const
{
    return m_frameResources.Current().commandBuffer;
}

} // namespace bhr
