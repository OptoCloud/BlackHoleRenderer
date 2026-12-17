// Renderer/Present.cpp - the frame's picture into the swapchain image: the blits of the
// storage image, of the display pass's output and of arbitrary images (post chains, the VR
// mirror), and the CPU-drawn boot frame.

#include "Renderer.h"
#include "Renderer/VkHelpers.h"

#include <cstdint>
#include <cstring>
#include <vector>

namespace bhr {

namespace {

// Writes into the present target wait for: the acquire semaphore (waited at
// COLOR_ATTACHMENT_OUTPUT), the colour writes of ImGui, earlier transfers and compute reads.
constexpr VkPipelineStageFlags2 kPresentTargetSrcStage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT
                                                       | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT
                                                       | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
constexpr VkAccessFlags2 kPresentTargetSrcAccess = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT
                                                 | VK_ACCESS_2_TRANSFER_WRITE_BIT;
// ImGui loads the attachment (LOAD_OP_LOAD) before it draws over it.
constexpr VkAccessFlags2 kColorAttachmentLoadStore = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT
                                                   | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;

} // namespace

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
    auto swapImage  = PresentImage();   // the swapchain image, or the compose image of a deep swapchain

    PresentTargetIn(cmd);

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

    PresentTargetOut(cmd);
}

void Renderer::BlitImagesToSwapchain(const std::vector<SwapchainBlit>& blits)
{
    auto cmd        = GetCurrentCmd();
    auto swapExtent = m_swapchain.GetExtent();
    auto swapImage  = PresentImage();   // the swapchain image, or the compose image of a deep swapchain

    PresentTargetIn(cmd);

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

    PresentTargetOut(cmd);
}

bool Renderer::PresentCpuFrame(const std::function<void(std::vector<uint32_t>&, uint32_t, uint32_t)>& draw)
{
    if (!BeginFrame())
        return false;
    const VkExtent2D ext = m_swapchain.GetExtent();
    std::vector<uint32_t> px;
    draw(px, ext.width, ext.height);
    // A deep swapchain: the bytes go to the UI layer (an 8-bit sRGB image like the 8-bit
    // swapchain), opaque, which the encode pass shows at UI white.
    const bool deep = OutputIsDeep();
    // The swapchain (or the UI layer) may be BGRA: swap red and blue so the bytes match.
    const VkFormat fmt = deep ? m_uiFormat : m_swapchain.GetFormat();
    if (fmt == VK_FORMAT_B8G8R8A8_SRGB || fmt == VK_FORMAT_B8G8R8A8_UNORM)
        for (uint32_t& p : px)
            p = (p & 0xFF00FF00u) | ((p & 0xFFu) << 16) | ((p >> 16) & 0xFFu);
    if (deep)
        for (uint32_t& p : px)
            p |= 0xFF000000u;

    Buffer staging;
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(px.size()) * sizeof(uint32_t);
    staging.Create(m_allocator, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU);
    void* mapped = staging.Map(m_allocator);
    std::memcpy(mapped, px.data(), static_cast<size_t>(bytes));
    staging.Unmap(m_allocator);
    staging.Flush(m_allocator);

    auto cmd = GetCurrentCmd();
    auto swapImage = deep ? m_encode.UiImage() : m_swapchain.GetImage(m_imageIndex);
    // Source stage = the stage the acquire semaphore is waited at (EndFrame), so the copy
    // waits for the presentation engine to release the image; for the UI layer it also
    // orders the copy after BeginFrame's clear.
    TransitionImage(cmd, swapImage, deep ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    kPresentTargetSrcStage, kPresentTargetSrcAccess,
                    VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkBufferImageCopy region{};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {ext.width, ext.height, 1};
    vkCmdCopyBufferToImage(cmd, staging.GetBuffer(), swapImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    TransitionImage(cmd, swapImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, kColorAttachmentLoadStore);
    EndFrame();
    WaitQueueIdle();
    staging.Destroy(m_allocator);
    return true;
}

VkImage Renderer::PresentImage() const
{
    return OutputIsDeep() ? m_encode.ComposeImage() : m_swapchain.GetImage(m_imageIndex);
}

// The swapchain image is discarded and made a blit target. The compose image of a deep
// swapchain already is one (OutputEncodePass::BeginFrame), and its contents are discarded too.
// The source scope starts at the stage the acquire semaphore is waited at
// (COLOR_ATTACHMENT_OUTPUT, EndFrame), as in OutputEncodePass::Record: a TOP_OF_PIPE source
// would let the blit run before the presentation engine released the image. Transfer and
// compute are in it too: an earlier blit of this frame and last frame's encode pass.
void Renderer::PresentTargetIn(VkCommandBuffer cmd)
{
    TransitionImage(cmd, PresentImage(),
                    VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    kPresentTargetSrcStage, kPresentTargetSrcAccess,
                    VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
}

// The swapchain image goes on to ImGui (color attachment); the compose image stays a
// transfer destination for the encode pass at EndFrame.
void Renderer::PresentTargetOut(VkCommandBuffer cmd)
{
    if (OutputIsDeep())
        return;
    TransitionImage(cmd, PresentImage(),
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, kColorAttachmentLoadStore);
}

} // namespace bhr
