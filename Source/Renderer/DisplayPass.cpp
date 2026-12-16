#include "Renderer/DisplayPass.h"

#include "Renderer/DescriptorAllocator.h"
#include "Renderer/VkHelpers.h"

#include <algorithm>

namespace bhr {

namespace {

// Mirrors the push block of Shaders/Composite/PreviewDisplay.hlsl.
struct PushDisplay
{
    uint32_t width;
    uint32_t height;
    float    exposureEV;
    uint32_t transform;
    float    ditherStrength;
    uint32_t ditherSeed;
    float    headroom;
    uint32_t pad;
};
static_assert(sizeof(PushDisplay) == 32);

} // namespace

void DisplayPass::Create(VkDevice device, PipelineCache* cache, const std::string& spvPath)
{
    m_pass.Create(device, cache, spvPath.c_str(), 1);
}

void DisplayPass::Bind(VkDevice device, VmaAllocator allocator, DescriptorAllocator& descriptors,
                       std::span<const VkImageView> sources, VkExtent2D extent)
{
    if (m_output.GetImage() == VK_NULL_HANDLE
        || m_output.GetWidth() != extent.width || m_output.GetHeight() != extent.height)
    {
        m_output.Destroy(allocator, device);
        m_output.Create(allocator, device, extent.width, extent.height, VK_FORMAT_R16G16B16A16_SFLOAT,
                        VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    }
    while (m_sets.size() < sources.size())
        m_sets.push_back(descriptors.Allocate(device, m_pass.SetLayout(0)));

    VkDescriptorImageInfo dst{};
    dst.imageView   = m_output.GetView();
    dst.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    for (size_t i = 0; i < sources.size(); ++i)
    {
        VkDescriptorImageInfo src{};
        src.imageView   = sources[i];
        src.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        const VkWriteDescriptorSet writes[2] = {
            MakeImageWrite(m_sets[i], 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &src),
            MakeImageWrite(m_sets[i], 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &dst),
        };
        vkUpdateDescriptorSets(device, 2, writes, 0, nullptr);
    }
}

void DisplayPass::Destroy(VkDevice device, VmaAllocator allocator)
{
    m_pass.Destroy(device);
    m_output.Destroy(allocator, device);
    m_sets.clear();   // freed with their pool
}

void DisplayPass::Record(VkCommandBuffer cmd, VkExtent2D active, const DisplayParams& params, size_t source) const
{
    const uint32_t w = std::min(active.width, m_output.GetWidth());
    const uint32_t h = std::min(active.height, m_output.GetHeight());

    // The source: whatever wrote it this frame (trace, sky pass, composite, post chain, upload) is visible.
    CmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                     VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT);
    // The output is rewritten: discard it, after the last blit that read it.
    CmdImageBarrier(cmd, m_output.GetImage(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                    VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT);

    m_pass.Bind(cmd, &m_sets[std::min(source, m_sets.size() - 1)], 1);
    m_pass.Push(cmd, PushDisplay{.width          = w,
                                 .height         = h,
                                 .exposureEV     = params.exposureEV,
                                 .transform      = static_cast<uint32_t>(params.transform),
                                 .ditherStrength = params.ditherStrength,
                                 .ditherSeed     = params.ditherSeed,
                                 .headroom       = params.headroom,
                                 .pad            = 0});
    vkCmdDispatch(cmd, (w + 7) / 8, (h + 7) / 8, 1);

    CmdImageBarrier(cmd, m_output.GetImage(), VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
}

} // namespace bhr
