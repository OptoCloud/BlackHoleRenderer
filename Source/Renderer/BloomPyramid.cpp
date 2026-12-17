#include "BloomPyramid.h"

#include "Renderer/DescriptorAllocator.h"
#include "Renderer/PipelineCache.h"
#include "Renderer/VkHelpers.h"

#include <vector>

namespace bhr {

namespace {

constexpr VkFormat kFormat = VK_FORMAT_R16G16B16A16_SFLOAT;

// Every level is rewritten each time, so its old contents are discarded.
void ToGeneral(VkCommandBuffer cmd, VkImage image)
{
    CmdImageBarrier(cmd, image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                    VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_READ_BIT);
}

uint32_t Groups(uint32_t n) { return (n + 7u) / 8u; }

} // namespace

void BloomPipelines::Create(VkDevice device, PipelineCache& cache)
{
    bright.Create(device, &cache, "Shaders/Composite/BloomDownsample.spv", 1);
    down.Create(device, &cache, "Shaders/Composite/BloomDown.spv", 0);
    up.Create(device, &cache, "Shaders/Composite/BloomUpsample.spv", 0);
}

void BloomPipelines::Destroy(VkDevice device)
{
    bright.Destroy(device);
    down.Destroy(device);
    up.Destroy(device);
}

void BloomPyramid::CreateImages(VkDevice device, VmaAllocator allocator, VkExtent2D full)
{
    for (int i = 0; i < kLevels; ++i)
        m_mip[i].Create(allocator, device, bloom::MipDim(full.width, i), bloom::MipDim(full.height, i),
                        kFormat, VK_IMAGE_USAGE_STORAGE_BIT);
}

void BloomPyramid::DestroyImages(VkDevice device, VmaAllocator allocator)
{
    for (Image& mip : m_mip)
        mip.Destroy(allocator, device);
}

void BloomPyramid::Bind(VkDevice device, DescriptorAllocator& descriptors, const BloomPipelines& pipes, VkImageView source)
{
    if (m_downDS[0] == VK_NULL_HANDLE)
    {
        for (VkDescriptorSet& ds : m_downDS) ds = descriptors.Allocate(device, pipes.SetLayout());
        for (VkDescriptorSet& ds : m_upDS)   ds = descriptors.Allocate(device, pipes.SetLayout());
    }

    VkDescriptorImageInfo src{};
    src.imageView   = source;
    src.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    VkDescriptorImageInfo mip[kLevels]{};
    for (int i = 0; i < kLevels; ++i)
    {
        mip[i].imageView   = m_mip[i].GetView();
        mip[i].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    }

    std::vector<VkWriteDescriptorSet> writes;
    const VkDescriptorType kImage = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    writes.push_back(MakeImageWrite(m_downDS[0], 0, kImage, &src));
    writes.push_back(MakeImageWrite(m_downDS[0], 1, kImage, &mip[0]));
    for (int i = 1; i < kLevels; ++i)
    {
        writes.push_back(MakeImageWrite(m_downDS[i], 0, kImage, &mip[i - 1]));
        writes.push_back(MakeImageWrite(m_downDS[i], 1, kImage, &mip[i]));
    }
    for (int i = 0; i < kLevels - 1; ++i)
    {
        const int coarse = kLevels - 1 - i;
        writes.push_back(MakeImageWrite(m_upDS[i], 0, kImage, &mip[coarse]));
        writes.push_back(MakeImageWrite(m_upDS[i], 1, kImage, &mip[coarse - 1]));
    }
    vkUpdateDescriptorSets(device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
}

void BloomPyramid::Record(VkCommandBuffer cmd, const BloomPipelines& pipes, VkExtent2D active, const BloomParams& params)
{
    const uint32_t w = active.width, h = active.height;
    for (const Image& mip : m_mip)
        ToGeneral(cmd, mip.GetImage());

    // Bright pass + first downsample: source -> level 0.
    pipes.bright.Bind(cmd, &m_downDS[0], 1);
    const bloom::PushBright pb{bloom::MipDim(w, 0), bloom::MipDim(h, 0), w, h,
                               params.exposure, params.threshold, params.knee, 0.0f};
    pipes.bright.Push(cmd, pb);
    vkCmdDispatch(cmd, Groups(pb.dstW), Groups(pb.dstH), 1);
    CmdComputeBarrier(cmd);

    // Downsample chain: level i-1 -> level i.
    pipes.down.Bind(cmd);
    for (int i = 1; i < kLevels; ++i)
    {
        pipes.down.BindSets(cmd, &m_downDS[i], 1);
        const bloom::PushDown pd{bloom::MipDim(w, i), bloom::MipDim(h, i), bloom::MipDim(w, i - 1), bloom::MipDim(h, i - 1)};
        pipes.down.Push(cmd, pd);
        vkCmdDispatch(cmd, Groups(pd.dstW), Groups(pd.dstH), 1);
        CmdComputeBarrier(cmd);
    }

    // Upsample chain: accumulate each coarser level into the next finer one.
    pipes.up.Bind(cmd);
    for (int i = 0; i < kLevels - 1; ++i)
    {
        const int coarse = kLevels - 1 - i, fine = coarse - 1;
        pipes.up.BindSets(cmd, &m_upDS[i], 1);
        const bloom::PushUp pu{bloom::MipDim(w, fine), bloom::MipDim(h, fine), bloom::MipDim(w, coarse), bloom::MipDim(h, coarse),
                               params.scatter, 0u};
        pipes.up.Push(cmd, pu);
        vkCmdDispatch(cmd, Groups(pu.fineW), Groups(pu.fineH), 1);
        CmdComputeBarrier(cmd);
    }
}

void BloomPyramid::RecordUnused(VkCommandBuffer cmd)
{
    ToGeneral(cmd, m_mip[0].GetImage());
}

} // namespace bhr
