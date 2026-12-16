#include "Renderer/OutputEncodePass.h"

#include "Renderer/DescriptorAllocator.h"
#include "Renderer/VkHelpers.h"

#include <array>

namespace bhr {

namespace {

// Mirrors the push block of Shaders/Composite/OutputEncode.hlsl.
struct PushEncode
{
    uint32_t width;
    uint32_t height;
    uint32_t encoding;
    uint32_t swapRedBlue;
    float    sceneWhite;
    float    uiWhite;
};
static_assert(sizeof(PushEncode) == 24);

// The format of the pass's output image for a swapchain format (same bit layout).
VkFormat OutputFormatFor(VkFormat swapFormat)
{
    switch (swapFormat)
    {
    case VK_FORMAT_R16G16B16A16_SFLOAT:      return VK_FORMAT_R16G16B16A16_SFLOAT;
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
    case VK_FORMAT_A2R10G10B10_UNORM_PACK32: return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    default:                                 return VK_FORMAT_UNDEFINED;
    }
}

constexpr VkImageSubresourceRange kColor{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

} // namespace

bool OutputEncodePass::CanWrite(VkPhysicalDevice phys, VkFormat format)
{
    const VkFormat out = OutputFormatFor(format);
    if (out == VK_FORMAT_UNDEFINED)
        return false;
    VkFormatProperties props{};
    vkGetPhysicalDeviceFormatProperties(phys, out, &props);
    constexpr VkFormatFeatureFlags kNeed = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
    return (props.optimalTilingFeatures & kNeed) == kNeed;
}

void OutputEncodePass::Configure(VkDevice device, VmaAllocator allocator, DescriptorAllocator& descriptors,
                                 PipelineCache* cache, VkFormat swapFormat, VkFormat uiFormat, VkExtent2D extent,
                                 const std::string& shaderDir)
{
    const VkFormat outFormat = OutputFormatFor(swapFormat);
    const bool tenBit = outFormat == VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    if (m_pass.pipeline == VK_NULL_HANDLE || OutputFormatFor(m_swapFormat) != outFormat)
    {
        m_pass.Destroy(device);
        const std::string spv = shaderDir + (tenBit ? "/Composite/OutputEncode10.spv" : "/Composite/OutputEncode.spv");
        m_pass.Create(device, cache, spv.c_str(), 1);
    }
    m_swapFormat  = swapFormat;
    m_swapRedBlue = swapFormat == VK_FORMAT_A2R10G10B10_UNORM_PACK32;
    m_extent      = extent;

    m_compose.Destroy(allocator, device);
    m_ui.Destroy(allocator, device);
    m_output.Destroy(allocator, device);
    m_compose.Create(allocator, device, extent.width, extent.height, VK_FORMAT_R16G16B16A16_SFLOAT,
                     VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    m_ui.Create(allocator, device, extent.width, extent.height, uiFormat,
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    m_output.Create(allocator, device, extent.width, extent.height, outFormat,
                    VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);

    m_set = descriptors.Allocate(device, m_pass.SetLayout(0));
    VkDescriptorImageInfo compose{.sampler = VK_NULL_HANDLE, .imageView = m_compose.GetView(),
                                  .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo ui{.sampler = VK_NULL_HANDLE, .imageView = m_ui.GetView(),
                             .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkDescriptorImageInfo out{.sampler = VK_NULL_HANDLE, .imageView = m_output.GetView(),
                              .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
    const std::array writes = {
        MakeImageWrite(m_set, 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &compose),
        MakeImageWrite(m_set, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &ui),
        MakeImageWrite(m_set, 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &out),
    };
    vkUpdateDescriptorSets(device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
}

void OutputEncodePass::reset() noexcept
{
    m_pass.reset();
    m_compose.reset();
    m_ui.reset();
    m_output.reset();
    m_set        = VK_NULL_HANDLE;   // freed with its pool
    m_swapFormat = VK_FORMAT_UNDEFINED;
    m_extent     = {0, 0};
}

void OutputEncodePass::BeginFrame(VkCommandBuffer cmd) const
{
    // The compose image is rewritten by this frame's blits, after last frame's encode read it.
    CmdImageBarrier(cmd, m_compose.GetImage(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_NONE,
                    VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    // The UI layer: transparent, then ready for ImGui.
    CmdImageBarrier(cmd, m_ui.GetImage(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_NONE,
                    VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    const VkClearColorValue clear{};
    vkCmdClearColorImage(cmd, m_ui.GetImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1, &kColor);
    CmdImageBarrier(cmd, m_ui.GetImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                    VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
}

void OutputEncodePass::Encode(VkCommandBuffer cmd, const OutputEncodeParams& params) const
{
    CmdImageBarrier(cmd, m_compose.GetImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                    VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT);
    CmdImageBarrier(cmd, m_ui.GetImage(), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    // The output is rewritten: discard it, after last frame's copy read it.
    CmdImageBarrier(cmd, m_output.GetImage(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                    VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_NONE,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT);

    m_pass.Bind(cmd, &m_set, 1);
    m_pass.Push(cmd, PushEncode{.width       = m_extent.width,
                                .height      = m_extent.height,
                                .encoding    = static_cast<uint32_t>(params.encoding),
                                .swapRedBlue = m_swapRedBlue ? 1u : 0u,
                                .sceneWhite  = params.sceneWhite,
                                .uiWhite     = params.uiWhite});
    vkCmdDispatch(cmd, (m_extent.width + 7) / 8, (m_extent.height + 7) / 8, 1);

    CmdImageBarrier(cmd, m_output.GetImage(), VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
}

void OutputEncodePass::Record(VkCommandBuffer cmd, VkImage swapImage, const OutputEncodeParams& params) const
{
    Encode(cmd, params);
    // Source stage = the stage the acquire semaphore is waited at, so the transition waits
    // for the presentation engine to release the image.
    CmdImageBarrier(cmd, swapImage, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_NONE,
                    VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkImageCopy region{};
    region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.extent         = {m_extent.width, m_extent.height, 1};
    vkCmdCopyImage(cmd, m_output.GetImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, swapImage,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    CmdImageBarrier(cmd, swapImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
}

} // namespace bhr
