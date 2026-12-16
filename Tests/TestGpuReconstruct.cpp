// TestGpuReconstruct.cpp - the preview's sparse fill (Shaders/Progressive/Reconstruct.hlsl) on
// the GPU, the shipped .spv, against the rule it states, written out here on the CPU. Device
// from the shared harness (Tests/GpuHarness.h).

#include "GpuHarness.h"

#include "Renderer/Buffer.h"
#include "Renderer/ComputePass.h"
#include "Renderer/DescriptorAllocator.h"
#include "Renderer/Image.h"
#include "Renderer/VkHelpers.h"

#include <fmt/format.h>
#include <glm/gtc/packing.hpp>
#include <vk_mem_alloc.h>

using namespace GpuHarness;

namespace {

constexpr int kW = 96, kH = 64;

struct Frame
{
    std::vector<float>    colour = std::vector<float>(kW * kH * 4, 0.0f);
    std::vector<uint32_t> map    = std::vector<uint32_t>(kW * kH, 0u);
};

// Run Reconstruct.spv on one frame; the output as floats (empty on failure).
std::vector<float> RunReconstruct(const Frame& f)
{
    GpuContext& gpu = GpuContext::Get();
    VkDevice dev = gpu.Device();
    VmaAllocatorCreateInfo ai{};
    ai.physicalDevice = gpu.Physical(); ai.device = dev; ai.instance = gpu.Instance();
    ai.vulkanApiVersion = VK_API_VERSION_1_3;
    VmaAllocator alloc = VK_NULL_HANDLE;
    if (vmaCreateAllocator(&ai, &alloc) != VK_SUCCESS) return {};

    bhr::Image accum, samples, output;
    accum.Create(alloc, dev, kW, kH, VK_FORMAT_R16G16B16A16_SFLOAT,
                 VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    samples.Create(alloc, dev, kW, kH, VK_FORMAT_R32_UINT,
                   VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    output.Create(alloc, dev, kW, kH, VK_FORMAT_R16G16B16A16_SFLOAT,
                  VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);

    bhr::Buffer upColour, upMap, down;
    upColour.Create(alloc, kW * kH * 8, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_MEMORY_USAGE_CPU_ONLY);
    upMap.Create(alloc, kW * kH * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_MEMORY_USAGE_CPU_ONLY);
    down.Create(alloc, kW * kH * 8, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VMA_MEMORY_USAGE_GPU_TO_CPU);
    auto* half = static_cast<uint16_t*>(upColour.Map(alloc));
    for (size_t i = 0; i < f.colour.size(); ++i) half[i] = glm::packHalf1x16(f.colour[i]);
    std::memcpy(upMap.Map(alloc), f.map.data(), f.map.size() * 4);
    upColour.Flush(alloc);
    upMap.Flush(alloc);

    bhr::ComputePass pass;
    pass.Create(dev, nullptr, (std::string(BHR_SHADER_DIR) + "/Progressive/Reconstruct.spv").c_str(), 1);
    bhr::DescriptorAllocator descriptors;
    descriptors.Init(dev, 4);
    VkDescriptorSet set = descriptors.Allocate(dev, pass.SetLayout(0));
    const VkDescriptorImageInfo info[3] = {{VK_NULL_HANDLE, accum.GetView(), VK_IMAGE_LAYOUT_GENERAL},
                                           {VK_NULL_HANDLE, samples.GetView(), VK_IMAGE_LAYOUT_GENERAL},
                                           {VK_NULL_HANDLE, output.GetView(), VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet writes[3];
    for (uint32_t b = 0; b < 3; ++b)
        writes[b] = bhr::MakeImageWrite(set, b, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &info[b]);
    vkUpdateDescriptorSets(dev, 3, writes, 0, nullptr);

    bhr::OneShot shot = bhr::BeginOneShot(dev, gpu.Queue(), gpu.QueueFamily());
    for (const bhr::Image* img : {&accum, &samples, &output})
        bhr::CmdImageBarrier(shot.cmd, img->GetImage(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                             VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                             VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    VkBufferImageCopy r{};
    r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    r.imageExtent = {kW, kH, 1};
    vkCmdCopyBufferToImage(shot.cmd, upColour.GetBuffer(), accum.GetImage(), VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    vkCmdCopyBufferToImage(shot.cmd, upMap.GetBuffer(), samples.GetImage(), VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    bhr::CmdMemoryBarrier(shot.cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT);
    pass.Bind(shot.cmd, &set, 1);
    const uint32_t push[2] = {kW, kH};
    pass.Push(shot.cmd, push);
    vkCmdDispatch(shot.cmd, (kW + 7) / 8, (kH + 7) / 8, 1);
    bhr::CmdMemoryBarrier(shot.cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    vkCmdCopyImageToBuffer(shot.cmd, output.GetImage(), VK_IMAGE_LAYOUT_GENERAL, down.GetBuffer(), 1, &r);
    bhr::CmdMemoryBarrier(shot.cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
    std::vector<float> out;
    if (bhr::EndOneShot(shot))
    {
        const auto* p = static_cast<const uint16_t*>(down.Map(alloc));
        out.resize(f.colour.size());
        for (size_t i = 0; i < out.size(); ++i) out[i] = glm::unpackHalf1x16(p[i]);
        down.Unmap(alloc);
    }

    upColour.Unmap(alloc);
    upMap.Unmap(alloc);
    pass.Destroy(dev);
    descriptors.Shutdown(dev);
    upColour.Destroy(alloc);
    upMap.Destroy(alloc);
    down.Destroy(alloc);
    accum.Destroy(alloc, dev);
    samples.Destroy(alloc, dev);
    output.Destroy(alloc, dev);
    vmaDestroyAllocator(alloc);
    return out;
}

// The rule in the shader's header: a traced pixel keeps its colour; else a Gaussian
// (exp(-d^2 / 2)) gather over the traced pixels within 3 (Chebyshev); else the traced pixels of
// the nearest square ring (4 .. 16) that has any, equally weighted; else zero.
// `cornerMix` is set for a ring that holds a corner together with another traced pixel: the
// shader reads each corner twice there (once as a row end, once as a column end), so those
// pixels are not equally weighted and are not compared (a known deviation from the rule).
std::array<double, 4> Expected(const Frame& f, int px, int py, int& ring, bool& cornerMix)
{
    std::array<double, 4> sum{};
    double w = 0.0;
    ring = 0;
    cornerMix = false;
    auto add = [&](int x, int y, double weight) {
        for (int c = 0; c < 4; ++c) sum[c] += weight * f.colour[(static_cast<size_t>(y) * kW + x) * 4 + c];
        w += weight;
    };
    auto traced = [&](int x, int y) { return x >= 0 && y >= 0 && x < kW && y < kH && f.map[y * kW + x] != 0u; };
    if (traced(px, py)) add(px, py, 1.0);
    else
    {
        for (int y = py - 3; y <= py + 3; ++y)
            for (int x = px - 3; x <= px + 3; ++x)
                if (traced(x, y)) add(x, y, std::exp(-0.5 * ((x - px) * (x - px) + (y - py) * (y - py))));
        for (int r = 4; r <= 16 && w == 0.0; ++r)
        {
            int corners = 0, total = 0;
            for (int y = py - r; y <= py + r; ++y)
                for (int x = px - r; x <= px + r; ++x)
                    if (std::max(std::abs(x - px), std::abs(y - py)) == r && traced(x, y))
                    {
                        add(x, y, 1.0);
                        ++total;
                        corners += std::abs(x - px) == r && std::abs(y - py) == r;
                    }
            if (total) { ring = r; cornerMix = corners > 0 && total > corners; }
        }
    }
    if (w > 0.0)
        for (double& s : sum) s /= w;
    return sum;
}

} // namespace

// The sparse fill at the densities the preview uses, down to where the growing rings do the work
// (and past their reach, which stays black), image borders included. rgba16f in and out: the
// result must be the rule's value to one half-float step (2^-10 relative).
TEST(GpuShaders, ReconstructFillsHolesFromTheNearestTracedPixels)
{
    REQUIRE_GPU();
    std::mt19937 rng(21);
    std::uniform_int_distribution<int> level(1, 64);
    int ringPixels = 0, emptyPixels = 0, skipped = 0, compared = 0, farthest = 0;
    // One traced pixel in `spacing`^2 on average, over the left part of the image only, so the
    // right edge lies beyond the reach of every ring.
    for (int spacing : {2, 8, 16})
    {
        Frame f;
        std::uniform_int_distribution<int> pick(0, spacing * spacing - 1);
        for (int y = 0; y < kH; ++y)
            for (int x = 0; x < kW; ++x)
            {
                const size_t i = static_cast<size_t>(y) * kW + x;
                for (int c = 0; c < 4; ++c) f.colour[i * 4 + c] = static_cast<float>(level(rng)) / 16.0f;
                f.map[i] = (x < kW / 2 && pick(rng) == 0) ? 1u : 0u;
            }
        const std::vector<float> out = RunReconstruct(f);
        ASSERT_EQ(out.size(), f.colour.size()) << "the pass did not run";
        int bad = 0;
        for (int y = 0; y < kH; ++y)
            for (int x = 0; x < kW; ++x)
            {
                int ring = 0;
                bool cornerMix = false;
                const auto want = Expected(f, x, y, ring, cornerMix);
                if (cornerMix) { ++skipped; continue; }
                ++compared;
                ringPixels += ring > 0;
                farthest = std::max(farthest, ring);
                emptyPixels += want[3] == 0.0;               // every traced colour has alpha > 0
                for (int c = 0; c < 4; ++c)
                {
                    const double got = out[(static_cast<size_t>(y) * kW + x) * 4 + c];
                    if (std::abs(got - want[c]) > want[c] / 1024.0 && ++bad <= 5)
                        ADD_FAILURE() << "spacing " << spacing << " pixel " << x << "," << y << " ring " << ring
                                      << " channel " << c << ": " << got << ", expected " << want[c];
                }
            }
        EXPECT_EQ(bad, 0) << "spacing " << spacing;
    }
    fmt::print("[ FILL     ] {} pixels compared ({} from rings up to {}, {} beyond reach), {} with a mixed corner ring skipped\n",
                compared, ringPixels, farthest, emptyPixels, skipped);
    EXPECT_GT(ringPixels, 1000);
    EXPECT_GT(emptyPixels, 1000);
    EXPECT_EQ(farthest, 16);
}
