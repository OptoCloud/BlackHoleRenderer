// TestGpuSamples.cpp - the preview's sample list (Shaders/Progressive/GenerateSamples.hlsl, the
// shipped .spv) on the GPU: every pixel it is asked to trace is appended exactly once, however
// the waves fall, and the count is what the density test and the hidden-area mask imply. The
// density test is re-evaluated on the CPU (the same interleaved gradient noise). Device from the
// shared harness (Tests/GpuHarness.h); the weak-field split and foveation are off (their own
// tests), so the camera and black-hole blocks are never read.

#include "GpuHarness.h"

#include "Renderer/Buffer.h"
#include "Renderer/ComputePass.h"
#include "Renderer/DescriptorAllocator.h"
#include "Renderer/Image.h"
#include "Renderer/VkHelpers.h"

#include <fmt/format.h>
#include <vk_mem_alloc.h>

using namespace GpuHarness;

namespace {

// Push constants of GenerateSamples.hlsl, field for field.
struct Push
{
    uint32_t width, height, frameIndex;
    float    density;
    uint32_t resetAccum, maxSamples;
    float    weakFieldB, nearDensity;
    uint32_t maskWidth, maskHeight;
    float    fovInnerDeg, fovWidthDeg, fovEdge, fovAxisX, fovAxisY, fovAxisZ, cullPt;
};
static_assert(sizeof(Push) == 17 * 4);

struct Result
{
    bool                  ran = false;
    uint32_t              count = 0;
    std::vector<uint32_t> list;      // maxSamples entries, 0xFFFFFFFF where never written
    std::vector<uint32_t> map;       // width x height
};

constexpr uint32_t kUnset = 0xFFFFFFFFu;

// One dispatch of GenerateSamples.spv. `mask` holds maskWidth x maskHeight bits (32 per uint).
Result RunGenerate(const Push& pc, const std::vector<uint32_t>& mask)
{
    Result res;
    GpuContext& gpu = GpuContext::Get();
    VkDevice dev = gpu.Device();
    VmaAllocatorCreateInfo ai{};
    ai.physicalDevice = gpu.Physical(); ai.device = dev; ai.instance = gpu.Instance();
    ai.vulkanApiVersion = VK_API_VERSION_1_3;
    VmaAllocator alloc = VK_NULL_HANDLE;
    if (vmaCreateAllocator(&ai, &alloc) != VK_SUCCESS) return res;

    const uint32_t w = pc.width, h = pc.height;
    bhr::Image samples, accum;
    samples.Create(alloc, dev, w, h, VK_FORMAT_R32_UINT,
                   VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    accum.Create(alloc, dev, w, h, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT);

    // The sky cube and sampler the shader declares for the weak-field split (never read here).
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT; ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = VK_FORMAT_R16G16B16A16_SFLOAT; ci.extent = {1, 1, 1}; ci.mipLevels = 1; ci.arrayLayers = 6;
    ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.tiling = VK_IMAGE_TILING_OPTIMAL; ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VmaAllocationCreateInfo vci{};
    vci.usage = VMA_MEMORY_USAGE_GPU_ONLY;
    VkImage cube = VK_NULL_HANDLE; VmaAllocation cubeMem = VK_NULL_HANDLE;
    vmaCreateImage(alloc, &ci, &vci, &cube, &cubeMem, nullptr);
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = cube; vi.viewType = VK_IMAGE_VIEW_TYPE_CUBE; vi.format = ci.format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 6};
    VkImageView cubeView = VK_NULL_HANDLE;
    vkCreateImageView(dev, &vi, nullptr, &cubeView);
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    VkSampler sampler = VK_NULL_HANDLE;
    vkCreateSampler(dev, &si, nullptr, &sampler);

    const VkDeviceSize listBytes = static_cast<VkDeviceSize>(pc.maxSamples) * 4;
    const VkBufferUsageFlags ssbo = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bhr::Buffer list, count, maskBuf, camera, hole, down;
    list.Create(alloc, std::max<VkDeviceSize>(listBytes, 16), ssbo, VMA_MEMORY_USAGE_CPU_ONLY);
    count.Create(alloc, 16, ssbo, VMA_MEMORY_USAGE_CPU_ONLY);
    maskBuf.Create(alloc, std::max<size_t>(mask.size() * 4, 16), ssbo, VMA_MEMORY_USAGE_CPU_ONLY);
    camera.Create(alloc, 4096, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VMA_MEMORY_USAGE_CPU_ONLY);
    hole.Create(alloc, 4096, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VMA_MEMORY_USAGE_CPU_ONLY);
    down.Create(alloc, static_cast<VkDeviceSize>(w) * h * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VMA_MEMORY_USAGE_GPU_TO_CPU);
    std::memset(list.Map(alloc), 0xFF, std::max<VkDeviceSize>(listBytes, 16));
    std::memset(count.Map(alloc), 0, 16);
    std::memset(maskBuf.Map(alloc), 0, std::max<size_t>(mask.size() * 4, 16));
    if (!mask.empty()) std::memcpy(maskBuf.Map(alloc), mask.data(), mask.size() * 4);
    std::memset(camera.Map(alloc), 0, 4096);
    std::memset(hole.Map(alloc), 0, 4096);
    for (bhr::Buffer* b : {&list, &count, &maskBuf, &camera, &hole}) b->Flush(alloc);

    bhr::ComputePass pass;
    pass.Create(dev, nullptr, (std::string(BHR_SHADER_DIR) + "/Progressive/GenerateSamples.spv").c_str(), 1);
    bhr::DescriptorAllocator descriptors;
    descriptors.Init(dev, 4);
    VkDescriptorSet set = descriptors.Allocate(dev, pass.SetLayout(0));
    const VkDescriptorBufferInfo bi[] = {{list.GetBuffer(), 0, VK_WHOLE_SIZE}, {count.GetBuffer(), 0, VK_WHOLE_SIZE},
                                         {camera.GetBuffer(), 0, 4096},         {hole.GetBuffer(), 0, 4096},
                                         {maskBuf.GetBuffer(), 0, VK_WHOLE_SIZE}};
    const VkDescriptorImageInfo ii[] = {{VK_NULL_HANDLE, samples.GetView(), VK_IMAGE_LAYOUT_GENERAL},
                                        {VK_NULL_HANDLE, accum.GetView(), VK_IMAGE_LAYOUT_GENERAL},
                                        {VK_NULL_HANDLE, cubeView, VK_IMAGE_LAYOUT_GENERAL},
                                        {sampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED}};
    const VkWriteDescriptorSet writes[] = {
        bhr::MakeBufferWrite(set, 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &bi[0]),
        bhr::MakeBufferWrite(set, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &bi[1]),
        bhr::MakeImageWrite(set, 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &ii[0]),
        bhr::MakeBufferWrite(set, 3, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &bi[2]),
        bhr::MakeBufferWrite(set, 4, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &bi[3]),
        bhr::MakeImageWrite(set, 5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &ii[1]),
        bhr::MakeImageWrite(set, 6, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &ii[2]),
        bhr::MakeImageWrite(set, 7, VK_DESCRIPTOR_TYPE_SAMPLER, &ii[3]),
        bhr::MakeBufferWrite(set, 8, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &bi[4])};
    vkUpdateDescriptorSets(dev, 9, writes, 0, nullptr);

    bhr::OneShot shot = bhr::BeginOneShot(dev, gpu.Queue(), gpu.QueueFamily());
    for (const bhr::Image* img : {&samples, &accum})
        bhr::CmdImageBarrier(shot.cmd, img->GetImage(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                             VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                             VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    VkImageMemoryBarrier cubeBarrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    cubeBarrier.newLayout = VK_IMAGE_LAYOUT_GENERAL; cubeBarrier.image = cube;
    cubeBarrier.srcQueueFamilyIndex = cubeBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    cubeBarrier.subresourceRange = vi.subresourceRange;
    vkCmdPipelineBarrier(shot.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &cubeBarrier);
    bhr::CmdMemoryBarrier(shot.cmd, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
    pass.Bind(shot.cmd, &set, 1);
    pass.Push(shot.cmd, pc);
    vkCmdDispatch(shot.cmd, (w + 7) / 8, (h + 7) / 8, 1);
    bhr::CmdMemoryBarrier(shot.cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_HOST_BIT,
                          VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_HOST_READ_BIT);
    VkBufferImageCopy r{};
    r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    r.imageExtent = {w, h, 1};
    vkCmdCopyImageToBuffer(shot.cmd, samples.GetImage(), VK_IMAGE_LAYOUT_GENERAL, down.GetBuffer(), 1, &r);
    bhr::CmdMemoryBarrier(shot.cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
    if (bhr::EndOneShot(shot))
    {
        res.ran = true;
        res.count = *static_cast<const uint32_t*>(count.Map(alloc));
        const auto* l = static_cast<const uint32_t*>(list.Map(alloc));
        res.list.assign(l, l + pc.maxSamples);
        const auto* m = static_cast<const uint32_t*>(down.Map(alloc));
        res.map.assign(m, m + static_cast<size_t>(w) * h);
        down.Unmap(alloc);
    }

    for (bhr::Buffer* b : {&list, &count, &maskBuf, &camera, &hole}) b->Unmap(alloc);
    pass.Destroy(dev);
    descriptors.Shutdown(dev);
    for (bhr::Buffer* b : {&list, &count, &maskBuf, &camera, &hole, &down}) b->Destroy(alloc);
    samples.Destroy(alloc, dev);
    accum.Destroy(alloc, dev);
    vkDestroySampler(dev, sampler, nullptr);
    vkDestroyImageView(dev, cubeView, nullptr);
    vmaDestroyImage(alloc, cube, cubeMem);
    vmaDestroyAllocator(alloc);
    return res;
}

Push Basic(uint32_t w, uint32_t h, float density, uint32_t frame)
{
    Push pc{};
    pc.width = w; pc.height = h; pc.frameIndex = frame; pc.density = density;
    pc.maxSamples = w * h;
    pc.fovEdge = 1.0f;                         // foveation off
    return pc;
}

// The shader's PixelHidden, in integers.
bool Hidden(const Push& pc, const std::vector<uint32_t>& mask, uint32_t x, uint32_t y)
{
    if (pc.maskWidth == 0) return false;
    const uint32_t mx = std::min((2 * x + 1) * pc.maskWidth / (2 * pc.width), pc.maskWidth - 1);
    const uint32_t my = std::min((2 * y + 1) * pc.maskHeight / (2 * pc.height), pc.maskHeight - 1);
    const uint32_t bit = my * pc.maskWidth + mx;
    return (mask[bit >> 5] >> (bit & 31) & 1u) != 0;
}

// Common/Random.hlsl InterleavedGradientNoise, in double.
double Noise(uint32_t x, uint32_t y, uint32_t frame)
{
    const double px = x + frame * 47.0, py = y + frame * 17.0;
    double t = 0.06711056 * px + 0.00583715 * py;
    t -= std::floor(t);
    t *= 52.9829189;
    return t - std::floor(t);
}

// The list the shader must have written, against the pixels the CPU says are traced: `sure` pixels
// must be in it, anything else in it must be `maybe` (a noise value so near the density, or the wrap
// at 0 and 1, that float rounding on the GPU may differ); no pixel twice; the count the shader's counter reached; the sample
// map's bit set for exactly the listed pixels (and the hidden ones, which are resolved at once).
struct Check { size_t sure = 0, maybe = 0, listed = 0; };
Check Verify(const Push& pc, const std::vector<uint32_t>& mask, const Result& r, bool allSure)
{
    Check c;
    const uint32_t w = pc.width, h = pc.height;
    std::vector<uint8_t> want(static_cast<size_t>(w) * h, 0);     // 2 = sure, 1 = maybe
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x)
        {
            if (Hidden(pc, mask, x, y)) continue;
            if (allSure) { want[y * w + x] = 2; ++c.sure; continue; }
            const double n = Noise(x, y, pc.frameIndex);
            // (near 0 or 1 the fraction may also wrap the other way)
            if (std::abs(n - pc.density) < 2e-3 || n < 2e-3 || n > 1.0 - 2e-3) { want[y * w + x] = 1; ++c.maybe; }
            else if (n < pc.density) { want[y * w + x] = 2; ++c.sure; }
        }
    EXPECT_TRUE(r.ran) << "the pass did not run";
    const size_t stored = std::min<size_t>(r.count, pc.maxSamples);
    std::vector<uint8_t> seen(want.size(), 0);
    for (size_t i = 0; i < r.list.size(); ++i)
    {
        const uint32_t e = r.list[i];
        if (i >= stored) { EXPECT_EQ(e, kUnset) << "slot " << i << " past the count was written"; continue; }
        const uint32_t x = e & 0xFFFFu, y = e >> 16;
        if (e == kUnset || x >= w || y >= h) { ADD_FAILURE() << "slot " << i << " below the count holds " << e; continue; }
        EXPECT_NE(want[y * w + x], 0) << "pixel " << x << "," << y << " listed but not traced, noise " << Noise(x, y, pc.frameIndex) << " density " << pc.density;
        EXPECT_EQ(seen[y * w + x]++, 0) << "pixel " << x << "," << y << " listed twice";
        EXPECT_EQ(r.map[y * w + x], 1u) << "pixel " << x << "," << y << " listed without its map bit";
    }
    c.listed = stored;
    if (pc.maxSamples >= c.sure + c.maybe)           // no cap in the way: nothing may be missing
    {
        for (size_t i = 0; i < want.size(); ++i)
            if (want[i] == 2) EXPECT_EQ(seen[i], 1) << "pixel " << i % w << "," << i / w << " traced but not listed, noise " << Noise(i % w, i / w, pc.frameIndex) << " density " << pc.density;
        EXPECT_GE(r.count, c.sure);
        EXPECT_LE(r.count, c.sure + c.maybe);
    }
    else
        EXPECT_GE(r.count, std::min<size_t>(c.sure, pc.maxSamples));
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x)
            if (Hidden(pc, mask, x, y)) EXPECT_EQ(r.map[y * w + x], 1u) << "hidden pixel " << x << "," << y;
            else if (!seen[y * w + x]) EXPECT_EQ(r.map[y * w + x], 0u) << "unlisted pixel " << x << "," << y << " marked";
    return c;
}

} // namespace

// Wave append over frame sizes whose rows do not fill a wave (1 wide, 8x8, 65x33, 257x129) and
// densities from sparse to nearly full, over several frames: every traced pixel once, the count
// the CPU's density test gives (up to the pixels whose noise is within 2e-3 of the density or of the wrap).
TEST(GpuShaders, GenerateSamplesAppendsEveryTracedPixelExactlyOnce)
{
    REQUIRE_GPU();
    size_t pixels = 0, listed = 0;
    for (auto [w, h] : {std::pair{1u, 1u}, {1u, 37u}, {8u, 8u}, {65u, 33u}, {257u, 129u}})
        for (float density : {0.02f, 0.3f, 0.5f, 0.97f})
            for (uint32_t frame : {0u, 1u, 7u})
            {
                const Push pc = Basic(w, h, density, frame);
                const Result r = RunGenerate(pc, {});
                const Check c = Verify(pc, {}, r, false);
                pixels += static_cast<size_t>(w) * h;
                listed += c.listed;
                if (HasFailure()) { ADD_FAILURE() << "frame " << w << "x" << h << " density " << density << " index " << frame; return; }
            }
    fmt::print("[ SAMPLES  ] {} of {} pixels listed over 60 dispatches\n", listed, pixels);
    EXPECT_GT(listed, 100000u);
}

// Density 1 with nothing else on takes the direct path (the list is the pixels in order); with a
// hidden-area mask (of another size than the frame, the governor's case) the hidden pixels are
// resolved black and never listed while every other pixel is, once.
TEST(GpuShaders, GenerateSamplesFullDensityAndHiddenAreaMask)
{
    REQUIRE_GPU();
    {
        const Push pc = Basic(70, 41, 1.0f, 3);
        const Result r = RunGenerate(pc, {});
        ASSERT_TRUE(r.ran);
        EXPECT_EQ(r.count, 70u * 41u);
        for (uint32_t i = 0; i < 70u * 41u; ++i)
            ASSERT_EQ(r.list[i], ((i / 70) << 16) | (i % 70)) << "slot " << i;
    }
    std::mt19937 rng(3);
    for (auto [maskW, maskH] : {std::pair{70u, 41u}, {100u, 64u}, {37u, 90u}})
        for (float density : {1.0f, 0.4f})
        {
            Push pc = Basic(70, 41, density, 2);
            pc.maskWidth = maskW; pc.maskHeight = maskH;
            std::vector<uint32_t> mask((maskW * maskH + 31) / 32);
            // The corners cut off, as a headset's lens does, plus scattered bits.
            for (uint32_t y = 0; y < maskH; ++y)
                for (uint32_t x = 0; x < maskW; ++x)
                {
                    const double dx = (x + 0.5) / maskW - 0.5, dy = (y + 0.5) / maskH - 0.5;
                    if (dx * dx + dy * dy > 0.16 || rng() % 17 == 0) mask[(y * maskW + x) >> 5] |= 1u << ((y * maskW + x) & 31);
                }
            const Result r = RunGenerate(pc, mask);
            const Check c = Verify(pc, mask, r, density >= 1.0f);
            if (density >= 1.0f)
            {
                EXPECT_EQ(r.count, c.sure) << "mask " << maskW << "x" << maskH;
                EXPECT_LT(c.sure, 70u * 41u);
            }
            EXPECT_GT(c.sure, 500u);
        }
}

// A list shorter than the traced set: the slots that exist hold distinct traced pixels, none is
// written past the cap, and the counter still counts every traced pixel (FixupIndirect clamps it).
TEST(GpuShaders, GenerateSamplesCapKeepsTheListValid)
{
    REQUIRE_GPU();
    Push pc = Basic(65, 33, 0.6f, 4);
    pc.maxSamples = 300;
    const Result r = RunGenerate(pc, {});
    const Check c = Verify(pc, {}, r, false);
    EXPECT_EQ(c.listed, 300u);
    EXPECT_GT(r.count, 300u);
    EXPECT_GE(r.count, c.sure);
    EXPECT_LE(r.count, c.sure + c.maybe);
}

TEST(GpuShaders, DesktopConsoleSkipsOnlyOpaquePixels)
{
    REQUIRE_GPU();
    Push pc = Basic(320,180,1.f,1);
    pc.maskWidth = 0xffffffffu;
    const Result r = RunGenerate(pc, {});
    ASSERT_TRUE(r.ran);
    ASSERT_LE(r.count,pc.width*pc.height);
    std::vector<bool> listed(pc.width*pc.height);
    for (uint32_t i=0; i<r.count; ++i)
    {
        const uint32_t x = r.list[i]&65535u, y = r.list[i]>>16;
        ASSERT_LT(x,pc.width);
        ASSERT_LT(y,pc.height);
        listed[y*pc.width+x] = true;
    }
    for (uint32_t y=0; y<pc.height; ++y)
        for (uint32_t x=0; x<pc.width; ++x)
        {
            const double edge = (std::min(x,pc.width-1-x)+.5)/pc.width;
            const double sill = std::min(.90,.735+edge*.165/.32);
            if ((y+.5)/pc.height < sill)
                ASSERT_TRUE(listed[y*pc.width+x]) << x << "," << y;
        }
    // The masked trapezoids total 7% + 2 * 0.30 * 0.16 / 2 of the screen.
    EXPECT_NEAR(double(r.count)/(pc.width*pc.height),.882,1./pc.height);
    pc.maskWidth = 0;
    const auto open = RunGenerate(pc,{});
    ASSERT_TRUE(open.ran);
    EXPECT_EQ(open.count,pc.width*pc.height);
}
