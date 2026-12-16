#include "Renderer.h"
#include "Platform/Window.h"
#include "FlatSpace/SkyRenderer.h"
#include "Utils/Log.h"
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

void Renderer::Init(Window& window, SkyRenderer& sky, const InitOptions& options)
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
    m_frameResources.Init(m_device.GetDevice(), m_device.GetGraphicsQueueFamily());
    // Initial pool. Grows 2x on demand, so this is just a hint — it's
    // better to slightly over-estimate so steady-state doesn't thrash.
    m_descriptorAllocator.Init(m_device.GetDevice(), 32);
    m_pipelineCache.Init(m_device.GetDevice(), "pipeline_cache.bin");
    m_timestamps.Init(m_device.GetDevice(), m_device.GetPhysicalDevice());
    if (options.onReadyToPresent)
        options.onReadyToPresent();

    sky.Init(m_device.GetDevice(), m_allocator, m_device.GetGraphicsQueue(), m_device.GetGraphicsQueueFamily());
    InitSkyPipeline(sky);

    LOG_INFO("Renderer initialized");
}

void Renderer::Shutdown()
{
    if (m_device.GetDevice() == VK_NULL_HANDLE) return;

    m_device.WaitIdle();

    ShutdownSkyPipeline();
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

void Renderer::InitSkyPipeline(SkyRenderer& sky)
{
    auto device = m_device.GetDevice();
    auto extent = GetRenderExtent();

    // Storage image for compute output
    m_storageImage.Create(m_allocator, device,
                          extent.width, extent.height,
                          VK_FORMAT_R16G16B16A16_SFLOAT,
                          VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);

    // Camera UBO (persistently mapped)
    m_cameraUBO.Create(m_allocator, sizeof(CameraData),
                       VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                       VMA_MEMORY_USAGE_CPU_TO_GPU);

    // Load sky shader + reflect layouts directly from the SPIR-V.
    m_skyPass.Create(device, &m_pipelineCache, "Shaders/FlatSpace/SkyTrace.spv", 2);

    // Allocate descriptor sets
    m_skyDS0 = m_descriptorAllocator.Allocate(device, m_skyPass.SetLayout(0));
    m_skyDS1 = m_descriptorAllocator.Allocate(device, m_skyPass.SetLayout(1));

    // Write set 0: camera UBO + storage image
    VkDescriptorBufferInfo bufInfo{};
    bufInfo.buffer = m_cameraUBO.GetBuffer();
    bufInfo.offset = 0;
    bufInfo.range = sizeof(CameraData);

    VkDescriptorImageInfo imgInfo{};
    imgInfo.imageView = m_storageImage.GetView();
    imgInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    VkWriteDescriptorSet writes[2] = {};
    writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].dstSet = m_skyDS0;
    writes[0].dstBinding = 0;
    writes[0].descriptorCount = 1;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    writes[0].pBufferInfo = &bufInfo;

    writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet = m_skyDS0;
    writes[1].dstBinding = 1;
    writes[1].descriptorCount = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    writes[1].pImageInfo = &imgInfo;

    vkUpdateDescriptorSets(device, 2, writes, 0, nullptr);

    RefreshSkyDescriptor(sky);

    m_display.Create(device, &m_pipelineCache);
    m_display.Bind(device, m_allocator, m_descriptorAllocator, m_storageImage.GetView(), extent);

    LOG_INFO("Sky compute pipeline created ({}x{})", extent.width, extent.height);
}

void Renderer::RefreshSkyDescriptor(SkyRenderer& sky)
{
    VkDevice device = m_device.GetDevice();

    // Set 1: cubemap (binding 0, SAMPLED_IMAGE) + sampler (binding 1, SAMPLER)
    VkDescriptorImageInfo cubemapInfo{};
    cubemapInfo.imageView   = sky.GetCubemapView();
    cubemapInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkDescriptorImageInfo samplerInfo{};
    samplerInfo.sampler = sky.GetSampler();

    VkWriteDescriptorSet skyWrites[2] = {};
    skyWrites[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    skyWrites[0].dstSet = m_skyDS1;
    skyWrites[0].dstBinding = 0;
    skyWrites[0].descriptorCount = 1;
    skyWrites[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    skyWrites[0].pImageInfo = &cubemapInfo;

    skyWrites[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    skyWrites[1].dstSet = m_skyDS1;
    skyWrites[1].dstBinding = 1;
    skyWrites[1].descriptorCount = 1;
    skyWrites[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    skyWrites[1].pImageInfo = &samplerInfo;

    vkUpdateDescriptorSets(device, 2, skyWrites, 0, nullptr);
}

void Renderer::SetSkyBlackHoleBuffer(VkBuffer buffer, VkDeviceSize size)
{
    VkDescriptorBufferInfo info{};
    info.buffer = buffer;
    info.offset = 0;
    info.range  = size;

    VkWriteDescriptorSet w{};
    w.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet          = m_skyDS1;
    w.dstBinding      = 2;
    w.descriptorCount = 1;
    w.descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    w.pBufferInfo     = &info;
    vkUpdateDescriptorSets(m_device.GetDevice(), 1, &w, 0, nullptr);
}

void Renderer::ShutdownSkyPipeline()
{
    auto device = m_device.GetDevice();

    m_display.Destroy(device, m_allocator);
    m_skyPass.Destroy(device);
    m_cameraUBO.Destroy(m_allocator);
    m_storageImage.Destroy(m_allocator, device);
}

void Renderer::TransitionImage(VkCommandBuffer cmd, VkImage image,
                                VkImageLayout oldLayout, VkImageLayout newLayout,
                                VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                                VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess)
{
    CmdImageBarrier(cmd, image, oldLayout, newLayout, srcStage, srcAccess, dstStage, dstAccess);
}

void Renderer::DispatchSky(const CameraData& camData)
{
    auto cmd = GetCurrentCmd();
    auto extent = GetRenderExtent();

    // Upload camera data
    CmdUpdateUniform(cmd, m_cameraUBO.GetBuffer(), &camData, static_cast<uint32_t>(sizeof(CameraData)));

    m_timestamps.WriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, "SkyBegin");

    // Transition storage image to GENERAL
    TransitionImage(cmd, m_storageImage.GetImage(),
                    VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                    VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT);

    // Bind pipeline and descriptors
    const VkDescriptorSet sets[] = {m_skyDS0, m_skyDS1};
    m_skyPass.Bind(cmd, sets, 2);

    // Push constants: width, height, the far tier's point lens and point of light.
    struct { uint32_t width, height, pad0, pad1; float lens[4]; float point[4]; } pc{
        extent.width, extent.height, 0u, 0u,
        {m_skyLens[0], m_skyLens[1], m_skyLens[2], m_skyLens[3]},
        {m_skyPoint[0], m_skyPoint[1], m_skyPoint[2], m_skyPoint[3]}};
    static_assert(sizeof(pc) == 48);
    m_skyPass.Push(cmd, pc);

    // Dispatch
    vkCmdDispatch(cmd, (extent.width + 7) / 8, (extent.height + 7) / 8, 1);

    m_timestamps.WriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, "SkyEnd");
}

void Renderer::BlitToSwapchain()
{
    auto cmd        = GetCurrentCmd();
    auto storageImg = m_storageImage.GetImage();

    TransitionImage(cmd, storageImg,
                    VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);

    // Use actual storage image dimensions for srcOffsets to avoid validation
    // errors if storage image and swapchain are momentarily different sizes.
    BlitImageToSwapchain(storageImg, m_storageImage.GetWidth(), m_storageImage.GetHeight());

    // Restore storageImage to GENERAL so the next frame's compute writes are valid.
    TransitionImage(cmd, storageImg,
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                    VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT);
}

void Renderer::PresentStorageImage(const DisplayParams& params)
{
    if (!m_display.Ready())
    {
        BlitToSwapchain();
        return;
    }
    const VkExtent2D e = m_display.GetExtent();
    m_display.Record(GetCurrentCmd(), e, params);   // leaves its image in TRANSFER_SRC_OPTIMAL
    BlitImageToSwapchain(m_display.GetImage(), e.width, e.height);
}

void Renderer::BlitImageToSwapchain(VkImage src, uint32_t w, uint32_t h)
{
    auto cmd        = GetCurrentCmd();
    auto swapExtent = m_swapchain.GetExtent();
    auto swapImage  = m_swapchain.GetImage(m_imageIndex);

    TransitionImage(cmd, swapImage,
                    VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                    VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);

    VkImageBlit2 region{};
    region.sType = VK_STRUCTURE_TYPE_IMAGE_BLIT_2;
    region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.srcSubresource.layerCount = 1;
    region.srcOffsets[1] = {static_cast<int32_t>(w), static_cast<int32_t>(h), 1};
    region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.dstSubresource.layerCount = 1;
    region.dstOffsets[1] = {static_cast<int32_t>(swapExtent.width),
                            static_cast<int32_t>(swapExtent.height), 1};

    VkBlitImageInfo2 blitInfo{};
    blitInfo.sType = VK_STRUCTURE_TYPE_BLIT_IMAGE_INFO_2;
    blitInfo.srcImage = src;
    blitInfo.srcImageLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    blitInfo.dstImage = swapImage;
    blitInfo.dstImageLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    blitInfo.regionCount = 1;
    blitInfo.pRegions = &region;
    // Same size: a 1:1 copy. Offscreen render of another size: scaled preview.
    const bool sameSize = w == swapExtent.width && h == swapExtent.height;
    blitInfo.filter = sameSize ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;

    vkCmdBlitImage2(cmd, &blitInfo);

    TransitionImage(cmd, swapImage,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
}

void Renderer::BlitImagesToSwapchain(const std::vector<SwapchainBlit>& blits)
{
    auto cmd        = GetCurrentCmd();
    auto swapExtent = m_swapchain.GetExtent();
    auto swapImage  = m_swapchain.GetImage(m_imageIndex);

    TransitionImage(cmd, swapImage,
                    VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                    VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);

    for (const SwapchainBlit& b : blits)
    {
        const auto x0 = static_cast<int32_t>(b.dstX0 * static_cast<float>(swapExtent.width) + 0.5f);
        const auto x1 = static_cast<int32_t>(b.dstX1 * static_cast<float>(swapExtent.width) + 0.5f);
        if (x1 <= x0)
            continue;

        VkImageBlit2 region{};
        region.sType = VK_STRUCTURE_TYPE_IMAGE_BLIT_2;
        region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.srcSubresource.layerCount = 1;
        region.srcOffsets[0] = {b.srcMin.x, b.srcMin.y, 0};
        region.srcOffsets[1] = {b.srcMax.x, b.srcMax.y, 1};
        region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.dstSubresource.layerCount = 1;
        region.dstOffsets[0] = {x0, 0, 0};
        region.dstOffsets[1] = {x1, static_cast<int32_t>(swapExtent.height), 1};

        VkBlitImageInfo2 blitInfo{};
        blitInfo.sType = VK_STRUCTURE_TYPE_BLIT_IMAGE_INFO_2;
        blitInfo.srcImage = b.image;
        blitInfo.srcImageLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        blitInfo.dstImage = swapImage;
        blitInfo.dstImageLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        blitInfo.regionCount = 1;
        blitInfo.pRegions = &region;
        blitInfo.filter = VK_FILTER_LINEAR;
        vkCmdBlitImage2(cmd, &blitInfo);
    }

    TransitionImage(cmd, swapImage,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
}

bool Renderer::PresentCpuFrame(const std::function<void(std::vector<uint32_t>&, uint32_t, uint32_t)>& draw)
{
    if (!BeginFrame())
        return false;
    const VkExtent2D ext = m_swapchain.GetExtent();
    std::vector<uint32_t> px;
    draw(px, ext.width, ext.height);
    // The swapchain may be BGRA: swap red and blue so the bytes match.
    const VkFormat fmt = m_swapchain.GetFormat();
    if (fmt == VK_FORMAT_B8G8R8A8_SRGB || fmt == VK_FORMAT_B8G8R8A8_UNORM)
        for (uint32_t& p : px)
            p = (p & 0xFF00FF00u) | ((p & 0xFFu) << 16) | ((p >> 16) & 0xFFu);

    Buffer staging;
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(px.size()) * sizeof(uint32_t);
    staging.Create(m_allocator, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU);
    void* mapped = staging.Map(m_allocator);
    std::memcpy(mapped, px.data(), static_cast<size_t>(bytes));
    staging.Unmap(m_allocator);
    staging.Flush(m_allocator);

    auto cmd = GetCurrentCmd();
    auto swapImage = m_swapchain.GetImage(m_imageIndex);
    TransitionImage(cmd, swapImage, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkBufferImageCopy region{};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {ext.width, ext.height, 1};
    vkCmdCopyBufferToImage(cmd, staging.GetBuffer(), swapImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    TransitionImage(cmd, swapImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    EndFrame();
    WaitQueueIdle();
    staging.Destroy(m_allocator);
    return true;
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
    // Before the sky pipeline exists (the start-up screen presents earlier) there is no storage
    // image to replace; InitSkyPipeline creates it at the then-current size.
    if (m_skyDS0 == VK_NULL_HANDLE)
        return;
    auto device = m_device.GetDevice();
    auto extent = GetRenderExtent();

    // An offscreen render keeps its image when only the window changed size.
    if (m_storageImage.GetImage() != VK_NULL_HANDLE
        && m_storageImage.GetWidth() == extent.width && m_storageImage.GetHeight() == extent.height
        && HasRenderExtentOverride())
        return;

    m_storageImage.Destroy(m_allocator, device);
    m_storageImage.Create(m_allocator, device,
                          extent.width, extent.height,
                          VK_FORMAT_R16G16B16A16_SFLOAT,
                          VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);

    // Update sky descriptor set 0 binding 1 to the new image view.
    VkDescriptorImageInfo imgInfo{};
    imgInfo.imageView   = m_storageImage.GetView();
    imgInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    VkWriteDescriptorSet w{};
    w.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet          = m_skyDS0;
    w.dstBinding      = 1;
    w.descriptorCount = 1;
    w.descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    w.pImageInfo      = &imgInfo;
    vkUpdateDescriptorSets(device, 1, &w, 0, nullptr);

    m_display.Bind(device, m_allocator, m_descriptorAllocator, m_storageImage.GetView(), extent);

    LOG_INFO("Storage image recreated ({}x{})", extent.width, extent.height);
}

bool Renderer::BeginFrame()
{
    m_resizedThisFrame = false;
    auto& frame = m_frameResources.Current();
    auto device = m_device.GetDevice();

    vkWaitForFences(device, 1, &frame.inFlight, VK_TRUE, UINT64_MAX);

    // Apply any deferred resize now that the GPU is done with this slot's work.
    if (m_pendingResize)
    {
        m_pendingResize = false;
        m_swapchain.Recreate(m_context, m_device, m_window->GetWidth(), m_window->GetHeight());
        RecreateStorageImage();
        m_resizedThisFrame = true;
        return false;
    }

    // Read previous frame's GPU timestamps
    m_timestamps.ReadResults(device, m_frameResources.FrameIndex());

    auto result = vkAcquireNextImageKHR(device, m_swapchain.GetSwapchain(),
                                         UINT64_MAX, frame.imageAvailable,
                                         VK_NULL_HANDLE, &m_imageIndex);

    if (result == VK_ERROR_OUT_OF_DATE_KHR)
    {
        m_swapchain.Recreate(m_context, m_device, m_window->GetWidth(), m_window->GetHeight());
        RecreateStorageImage();
        m_resizedThisFrame = true;
        return false;
    }

    vkResetFences(device, 1, &frame.inFlight);
    vkResetCommandBuffer(frame.commandBuffer, 0);

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(frame.commandBuffer, &beginInfo);

    m_timestamps.Reset(frame.commandBuffer, m_frameResources.FrameIndex());

    return true;
}

void Renderer::EndFrame()
{
    auto& frame = m_frameResources.Current();
    auto cmd = frame.commandBuffer;

    m_timestamps.WriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, "FrameEnd");

    TransitionImage(cmd, m_swapchain.GetImage(m_imageIndex),
                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, 0);

    vkEndCommandBuffer(cmd);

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

    auto result = vkQueuePresentKHR(m_device.GetGraphicsQueue(), &presentInfo);

    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR || m_window->WasResized())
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
    vkWaitForFences(device, 1, &frame.inFlight, VK_TRUE, UINT64_MAX);
    if (m_pendingResize)
        return false;   // the next BeginFrame (window visible again) applies it
    m_timestamps.ReadResults(device, m_frameResources.FrameIndex());
    vkResetFences(device, 1, &frame.inFlight);
    vkResetCommandBuffer(frame.commandBuffer, 0);
    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(frame.commandBuffer, &beginInfo);
    m_timestamps.Reset(frame.commandBuffer, m_frameResources.FrameIndex());
    return true;
}

void Renderer::EndComputeFrame()
{
    auto& frame = m_frameResources.Current();
    auto cmd = frame.commandBuffer;
    m_timestamps.WriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, "FrameEnd");
    vkEndCommandBuffer(cmd);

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
