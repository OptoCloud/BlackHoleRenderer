// TestGpuDisplay.cpp - the display passes on the GPU: the swapchain encode pass
// (Renderer/OutputEncodePass, Composite/OutputEncode*.hlsl) against the closed forms of
// Post/PostDisplayEncode.hlsli evaluated on the CPU, and the 8-bit display pass
// (Composite/PreviewDisplay.hlsl) against its own pre-HDR source (Tests/PreviewDisplayGolden.hlsl):
// with headroom 1 the bits must be identical, so the 8-bit path never drifts.
//
// Tolerances:
//   - 10-bit codes (sRGB and PQ): the GPU pow is exp2(y log2 x) with a few ulp of error in
//     log2; PQ's outer exponent m2 = 78.8 turns that into about 79 x 3 x 2^-23 = 3e-5 of E,
//     0.03 of a code (sRGB's 1/2.4 far less). So a code must match the CPU's unless the
//     CPU value lies within 0.05 codes of a rounding boundary, where it may be one off.
//   - fp16 outputs (scRGB, fp16 sRGB): the store rounds to half (2^-11 relative); with the
//     fp32 error on top, |gpu - cpu| <= 2^-10 |cpu| + 1e-7.
//   - The UI layer is an 8-bit sRGB image decoded by the sampler; its decode may differ
//     from the CPU's sRGB function by the format's conversion tolerance, so the tests that
//     need exact codes use only UI codes 0 and 255 (exact in both), and the half-covered
//     UI is checked in fp16 with a 1e-3 relative bound for the decode.
//
// Device: the first Vulkan 1.3 device, discrete first (BHR_TEST_GPU=<substring>); none ->
// SKIPPED. Every dispatch is one tiny image, far under the TDR limit.

#include <fmt/format.h>
#include <gtest/gtest.h>

#include "PostProcessCore/DisplayEncode.h"
#include "Renderer/Buffer.h"
#include "Renderer/DescriptorAllocator.h"
#include "Renderer/DisplayPass.h"
#include "Renderer/Image.h"
#include "Renderer/OutputEncodePass.h"
#include "Renderer/VkHelpers.h"
#include "Utils/Half.h"

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <utility>
#include <vector>

using namespace bhr;
using geo::Half4;

namespace {

const std::string kShaderDir = BHR_SHADER_DIR;

// A compute device with a VMA allocator and a descriptor allocator, for the whole suite.
class DisplayGpu
{
public:
    static DisplayGpu& Get()
    {
        static DisplayGpu g;
        return g;
    }
    [[nodiscard]] bool Ok() const { return m_ok; }
    [[nodiscard]] const std::string& Why() const { return m_why; }

    VkPhysicalDevice    phys  = VK_NULL_HANDLE;
    VkDevice            dev   = VK_NULL_HANDLE;
    VkQueue             queue = VK_NULL_HANDLE;
    uint32_t            qf    = 0;
    VmaAllocator        alloc = VK_NULL_HANDLE;
    DescriptorAllocator descriptors;

    // Records `rec` into a one-shot command buffer and waits for it.
    template<class F>
    bool Run(F&& rec)
    {
        OneShot shot = BeginOneShot(dev, queue, qf);
        rec(shot.cmd);
        return EndOneShot(shot);
    }

    DisplayGpu(const DisplayGpu&)            = delete;
    DisplayGpu& operator=(const DisplayGpu&) = delete;

private:
    DisplayGpu() { m_ok = Init(); }
    ~DisplayGpu()
    {
        if (dev)
        {
            vkDeviceWaitIdle(dev);
            descriptors.Shutdown(dev);
            if (alloc) vmaDestroyAllocator(alloc);
            vkDestroyDevice(dev, nullptr);
        }
        if (m_inst) vkDestroyInstance(m_inst, nullptr);
    }

    bool Init()
    {
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = "BlackHoleGpuDisplay";
        app.apiVersion       = VK_API_VERSION_1_3;
        VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ici.pApplicationInfo = &app;
        if (vkCreateInstance(&ici, nullptr, &m_inst) != VK_SUCCESS) return Fail("no Vulkan 1.3 instance");
        uint32_t n = 0;
        vkEnumeratePhysicalDevices(m_inst, &n, nullptr);
        std::vector<VkPhysicalDevice> devs(n);
        vkEnumeratePhysicalDevices(m_inst, &n, devs.data());
        const char* want = std::getenv("BHR_TEST_GPU");
        int best = -1;
        for (VkPhysicalDevice d : devs)
        {
            VkPhysicalDeviceProperties p{};
            vkGetPhysicalDeviceProperties(d, &p);
            if (p.apiVersion < VK_API_VERSION_1_3) continue;
            if (want && std::string(p.deviceName).find(want) == std::string::npos) continue;
            const int score = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3
                            : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2 : 1;
            if (score > best) { best = score; phys = d; }
        }
        if (!phys) return Fail("no Vulkan 1.3 device");
        uint32_t qn = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(phys, &qn, nullptr);
        std::vector<VkQueueFamilyProperties> qfp(qn);
        vkGetPhysicalDeviceQueueFamilyProperties(phys, &qn, qfp.data());
        qf = UINT32_MAX;
        for (uint32_t i = 0; i < qn && qf == UINT32_MAX; ++i)
            if ((qfp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && (qfp[i].queueFlags & VK_QUEUE_COMPUTE_BIT)) qf = i;
        if (qf == UINT32_MAX) return Fail("no graphics + compute queue");
        VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        f13.synchronization2 = VK_TRUE;
        f13.maintenance4 = VK_TRUE;   // ComputePass frees unused set layouts
        const float prio = 1.0f;
        VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        qci.queueFamilyIndex = qf;
        qci.queueCount       = 1;
        qci.pQueuePriorities = &prio;
        VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        dci.pNext                = &f13;
        dci.queueCreateInfoCount = 1;
        dci.pQueueCreateInfos    = &qci;
        if (vkCreateDevice(phys, &dci, nullptr, &dev) != VK_SUCCESS) return Fail("vkCreateDevice failed");
        vkGetDeviceQueue(dev, qf, 0, &queue);
        VmaAllocatorCreateInfo ai{};
        ai.physicalDevice   = phys;
        ai.device           = dev;
        ai.instance         = m_inst;
        ai.vulkanApiVersion = VK_API_VERSION_1_3;
        if (vmaCreateAllocator(&ai, &alloc) != VK_SUCCESS) return Fail("vmaCreateAllocator failed");
        descriptors.Init(dev, 32);
        return true;
    }
    bool Fail(const char* why)
    {
        m_why = why;
        return false;
    }

    VkInstance  m_inst = VK_NULL_HANDLE;
    bool        m_ok   = false;
    std::string m_why;
};

#define REQUIRE_GPU_DISPLAY()                                                           \
    do {                                                                                \
        if (!DisplayGpu::Get().Ok()) GTEST_SKIP() << DisplayGpu::Get().Why();           \
    } while (0)

// A host-visible staging buffer of `bytes`, mapped.
struct Staging
{
    Buffer buf;
    void*  ptr = nullptr;
    Staging(VmaAllocator a, VkDeviceSize bytes, VkBufferUsageFlags usage) : m_alloc(a)
    {
        buf.Create(a, bytes, usage, VMA_MEMORY_USAGE_GPU_TO_CPU);
        ptr = buf.Map(a);
    }
    ~Staging()
    {
        buf.Unmap(m_alloc);
        buf.Destroy(m_alloc);
    }
    Staging(const Staging&)            = delete;
    Staging& operator=(const Staging&) = delete;

private:
    VmaAllocator m_alloc;
};

VkBufferImageCopy WholeImage(uint32_t w, uint32_t h)
{
    VkBufferImageCopy r{};
    r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    r.imageExtent      = {w, h, 1};
    return r;
}

// ---------------------------------------------------------------------------
// The 8-bit display pass: the shipped shader against its pre-HDR source.
// ---------------------------------------------------------------------------

std::vector<Half4> RunDisplay(const std::string& spv, const DisplayParams& p, int w, int h, const std::vector<Half4>& in)
{
    DisplayGpu& g = DisplayGpu::Get();
    const VkExtent2D ext{static_cast<uint32_t>(w), static_cast<uint32_t>(h)};
    const VkDeviceSize bytes = in.size() * sizeof(Half4);
    Image src;
    src.Create(g.alloc, g.dev, ext.width, ext.height, VK_FORMAT_R16G16B16A16_SFLOAT,
               VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    DisplayPass pass;
    pass.Create(g.dev, nullptr, spv);
    pass.Bind(g.dev, g.alloc, g.descriptors, src.GetView(), ext);
    Staging up(g.alloc, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    Staging down(g.alloc, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    std::memcpy(up.ptr, in.data(), bytes);
    std::vector<Half4> out;
    const bool ok = g.Run([&](VkCommandBuffer cmd) {
        CmdImageBarrier(cmd, src.GetImage(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                        VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                        VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        const VkBufferImageCopy r = WholeImage(ext.width, ext.height);
        vkCmdCopyBufferToImage(cmd, up.buf.GetBuffer(), src.GetImage(), VK_IMAGE_LAYOUT_GENERAL, 1, &r);
        pass.Record(cmd, ext, p);   // makes the upload visible itself; ends in TRANSFER_SRC
        vkCmdCopyImageToBuffer(cmd, pass.GetImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, down.buf.GetBuffer(), 1, &r);
        CmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                         VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
    });
    if (ok)
    {
        out.resize(in.size());
        std::memcpy(out.data(), down.ptr, bytes);
    }
    pass.Destroy(g.dev, g.alloc);
    src.Destroy(g.alloc, g.dev);
    return out;
}

// Linear HDR over 30 stops (and a few zeros, negatives and huge values), alpha varied.
std::vector<Half4> HdrNoise(int w, int h, uint32_t seed)
{
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> stops(-20.0f, 10.0f);
    std::vector<Half4> img(static_cast<size_t>(w) * h);
    for (size_t i = 0; i < img.size(); ++i)
    {
        Vec3 c(std::exp2(stops(rng)), std::exp2(stops(rng)), std::exp2(stops(rng)));
        if (i % 97 == 0) c = Vec3(0.0f);
        if (i % 89 == 0) c = Vec3(60000.0f, 0.5f, 1e-7f);
        img[i] = geo::ToHalf4(c, static_cast<float>(i % 7) / 6.0f);
    }
    return img;
}

TEST(GpuDisplay, PreviewHeadroomOneIsBitIdenticalToTheOldPass)
{
    REQUIRE_GPU_DISPLAY();
    const int w = 96, h = 64;
    const std::vector<Half4> in = HdrNoise(w, h, 3u);
    const std::string now = kShaderDir + "/Composite/PreviewDisplay.spv";
    const std::string old = kShaderDir + "/Tests/PreviewDisplayGolden.spv";
    const DisplayParams cases[] = {
        {.transform = DisplayTransform::ExposureReinhard, .exposureEV = 0.0f},
        {.transform = DisplayTransform::ExposureReinhard, .exposureEV = -3.7f},
        {.transform = DisplayTransform::ExposureReinhard, .exposureEV = 2.25f, .ditherStrength = 1.0f, .ditherSeed = 5u},
        {.transform = DisplayTransform::Passthrough, .ditherStrength = 1.0f, .ditherSeed = 9u},
        {.transform = DisplayTransform::Passthrough},
    };
    for (const DisplayParams& p : cases)
    {
        const std::vector<Half4> a = RunDisplay(now, p, w, h, in);
        const std::vector<Half4> b = RunDisplay(old, p, w, h, in);
        ASSERT_EQ(a.size(), in.size());
        ASSERT_EQ(b.size(), in.size());
        EXPECT_EQ(std::memcmp(a.data(), b.data(), a.size() * sizeof(Half4)), 0)
            << "transform " << static_cast<int>(p.transform) << " EV " << p.exposureEV;
    }
}

// Headroom above 1: x / (1 + x / h) per channel, as the CPU twin computes it from the same
// half input (EV 0, so no exp2), within the half rounding of the output.
TEST(GpuDisplay, PreviewHeadroomMatchesTheClosedForm)
{
    REQUIRE_GPU_DISPLAY();
    const int w = 64, h = 32;
    const std::vector<Half4> in = HdrNoise(w, h, 7u);
    const float headroom = 4.5f;
    const std::vector<Half4> out = RunDisplay(kShaderDir + "/Composite/PreviewDisplay.spv",
                                              {.exposureEV = 0.0f, .headroom = headroom}, w, h, in);
    ASSERT_EQ(out.size(), in.size());
    for (size_t i = 0; i < in.size(); ++i)
    {
        const post::float3 x(geo::HalfBitsToFloat(in[i].x), geo::HalfBitsToFloat(in[i].y), geo::HalfBitsToFloat(in[i].z));
        const post::float3 want = post::TonemapReinhardH(x, headroom);
        const float got[3] = {geo::HalfBitsToFloat(out[i].x), geo::HalfBitsToFloat(out[i].y), geo::HalfBitsToFloat(out[i].z)};
        for (int c = 0; c < 3; ++c)
            ASSERT_NEAR(got[c], want[c], std::ldexp(std::fabs(want[c]), -10) + 1e-7f) << "pixel " << i << " ch " << c;
        EXPECT_EQ(geo::HalfBitsToFloat(out[i].w), 1.0f);
    }
}

// ---------------------------------------------------------------------------
// The swapchain encode pass.
// ---------------------------------------------------------------------------

// One run of the encode pass on a compose image and a UI layer (BGRA8 sRGB bytes, packed
// B | G << 8 | R << 16 | A << 24); returns the output image's raw texels (one uint32 per
// pixel for 10-bit, four halfs for fp16).
struct EncodeRun
{
    std::vector<uint32_t> packed;   // 10-bit formats
    std::vector<Half4>    halfs;    // fp16
};

EncodeRun RunEncode(VkFormat swapFormat, int w, int h, const std::vector<Half4>& scene,
                    const std::vector<uint32_t>& uiBgra, const OutputEncodeParams& params)
{
    DisplayGpu& g = DisplayGpu::Get();
    const VkExtent2D ext{static_cast<uint32_t>(w), static_cast<uint32_t>(h)};
    OutputEncodePass pass;
    pass.Configure(g.dev, g.alloc, g.descriptors, nullptr, swapFormat, VK_FORMAT_B8G8R8A8_SRGB, ext, kShaderDir);
    const bool tenBit = swapFormat != VK_FORMAT_R16G16B16A16_SFLOAT;
    const VkDeviceSize sceneBytes = scene.size() * sizeof(Half4);
    const VkDeviceSize uiBytes    = uiBgra.size() * sizeof(uint32_t);
    const VkDeviceSize outBytes   = static_cast<VkDeviceSize>(w) * h * (tenBit ? 4 : 8);
    Staging upScene(g.alloc, sceneBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    Staging upUi(g.alloc, uiBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    Staging down(g.alloc, outBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    std::memcpy(upScene.ptr, scene.data(), sceneBytes);
    std::memcpy(upUi.ptr, uiBgra.data(), uiBytes);
    EncodeRun run;
    const bool ok = g.Run([&](VkCommandBuffer cmd) {
        const VkBufferImageCopy r = WholeImage(ext.width, ext.height);
        pass.BeginFrame(cmd);   // compose: TRANSFER_DST; UI: cleared, COLOR_ATTACHMENT
        vkCmdCopyBufferToImage(cmd, upScene.buf.GetBuffer(), pass.ComposeImage(),
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
        // The UI layer as ImGui would leave it: written, in COLOR_ATTACHMENT_OPTIMAL.
        CmdImageBarrier(cmd, pass.UiImage(), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        vkCmdCopyBufferToImage(cmd, upUi.buf.GetBuffer(), pass.UiImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
        CmdImageBarrier(cmd, pass.UiImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        pass.Encode(cmd, params);   // output ends in TRANSFER_SRC
        vkCmdCopyImageToBuffer(cmd, pass.OutputImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, down.buf.GetBuffer(), 1, &r);
        CmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                         VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
    });
    if (ok)
    {
        if (tenBit)
        {
            run.packed.resize(static_cast<size_t>(w) * h);
            std::memcpy(run.packed.data(), down.ptr, outBytes);
        }
        else
        {
            run.halfs.resize(static_cast<size_t>(w) * h);
            std::memcpy(run.halfs.data(), down.ptr, outBytes);
        }
    }
    pass.reset();
    return run;
}

// A ramp of display-relative values: 0, then 1e-5 .. 50 log-spaced, per channel offset.
std::vector<Half4> SceneRamp(int w, int h)
{
    std::vector<Half4> img(static_cast<size_t>(w) * h);
    const size_t n = img.size();
    for (size_t i = 0; i < n; ++i)
    {
        const float t = static_cast<float>(i) / static_cast<float>(n - 1);
        const float v = i == 0 ? 0.0f : std::exp2(-16.6f + t * 22.3f);
        img[i] = geo::ToHalf4(Vec3(v, v * 0.71f, v * 1.37f), 1.0f);
    }
    return img;
}

post::float3 HalfRgb(const Half4& p)
{
    return {geo::HalfBitsToFloat(p.x), geo::HalfBitsToFloat(p.y), geo::HalfBitsToFloat(p.z)};
}

// The UI layer's texel as the shader reads it (sRGB decoded, premultiplied); exact for the
// codes 0 and 255.
post::float4 UiLinear(uint32_t bgra)
{
    const auto ch = [&](int shift) { return post::DitherSrgbDecode(static_cast<float>((bgra >> shift) & 0xFFu) / 255.0f); };
    return {ch(16), ch(8), ch(0), static_cast<float>(bgra >> 24) / 255.0f};
}

// Checks one 10-bit code against the CPU's encoded value (see the tolerance note on top).
void ExpectCode(uint32_t got, float wantE, size_t pixel, int ch)
{
    const float scaled = std::clamp(wantE, 0.0f, 1.0f) * 1023.0f;
    const uint32_t want = post::Code10(wantE);
    const float fromBoundary = std::fabs(scaled - std::floor(scaled) - 0.5f);
    if (fromBoundary < 0.05f)
        EXPECT_LE(std::abs(static_cast<int>(got) - static_cast<int>(want)), 1) << "pixel " << pixel << " ch " << ch;
    else
        EXPECT_EQ(got, want) << "pixel " << pixel << " ch " << ch << " E " << wantE;
}

struct EncodeCase
{
    VkFormat           format;
    OutputEncodeParams params;
    const char*        name;
};

// Every encoding and output format against the CPU closed form: transparent UI everywhere
// except an opaque white and an opaque black column (codes 255 and 0, exact on both sides).
TEST(GpuDisplay, EncodeMatchesTheClosedForm)
{
    REQUIRE_GPU_DISPLAY();
    const int w = 64, h = 48;
    const std::vector<Half4> scene = SceneRamp(w, h);
    std::vector<uint32_t> ui(scene.size(), 0u);
    for (int y = 0; y < h; ++y)
    {
        ui[static_cast<size_t>(y) * w + 5]  = 0xFFFFFFFFu;   // opaque white
        ui[static_cast<size_t>(y) * w + 11] = 0xFF000000u;   // opaque black
    }
    const EncodeCase cases[] = {
        {VK_FORMAT_A2B10G10R10_UNORM_PACK32, {OutputEncoding::Srgb, 80.0f, 80.0f}, "sdr10"},
        {VK_FORMAT_R16G16B16A16_SFLOAT, {OutputEncoding::Srgb, 80.0f, 80.0f}, "sdr16"},
        {VK_FORMAT_R16G16B16A16_SFLOAT, {OutputEncoding::ScRgb, 240.0f, 180.0f}, "scrgb"},
        {VK_FORMAT_A2B10G10R10_UNORM_PACK32, {OutputEncoding::Hdr10, 203.0f, 150.0f}, "hdr10"},
        {VK_FORMAT_A2R10G10B10_UNORM_PACK32, {OutputEncoding::Hdr10, 203.0f, 150.0f}, "hdr10 a2r10g10b10"},
    };
    for (const EncodeCase& c : cases)
    {
        SCOPED_TRACE(c.name);
        if (!OutputEncodePass::CanWrite(DisplayGpu::Get().phys, c.format))
        {
            fmt::print("  [{}] output format not storable on this device, skipped\n", c.name);
            continue;
        }
        const EncodeRun run = RunEncode(c.format, w, h, scene, ui, c.params);
        const bool swapRb = c.format == VK_FORMAT_A2R10G10B10_UNORM_PACK32;
        for (size_t i = 0; i < scene.size(); ++i)
        {
            const post::float3 want = post::ComposeAndEncode(HalfRgb(scene[i]), UiLinear(ui[i]), c.params.sceneWhite,
                                                             c.params.uiWhite, static_cast<uint32_t>(c.params.encoding));
            if (!run.packed.empty())
            {
                const uint32_t p = run.packed[i];
                uint32_t code[3] = {p & 0x3FFu, (p >> 10) & 0x3FFu, (p >> 20) & 0x3FFu};
                if (swapRb) std::swap(code[0], code[2]);
                for (int ch = 0; ch < 3; ++ch)
                    ExpectCode(code[ch], want[ch], i, ch);
                ASSERT_EQ(p >> 30, 3u);   // alpha 1
            }
            else
            {
                ASSERT_FALSE(run.halfs.empty());
                const post::float3 got = HalfRgb(run.halfs[i]);
                for (int ch = 0; ch < 3; ++ch)
                    ASSERT_NEAR(got[ch], want[ch], std::ldexp(std::fabs(want[ch]), -10) + 1e-7f) << "pixel " << i;
            }
        }
    }
}

// The golden PQ table through the GPU pass: d = 1 at paper white = the table's nits.
TEST(GpuDisplay, Hdr10GoldenCodes)
{
    REQUIRE_GPU_DISPLAY();
    if (!OutputEncodePass::CanWrite(DisplayGpu::Get().phys, VK_FORMAT_A2B10G10R10_UNORM_PACK32))
        GTEST_SKIP() << "A2B10G10R10 is not storable on this device";
    struct G { float nits; uint32_t code; };
    const G golden[] = {{0.1f, 64}, {1.0f, 153}, {10.0f, 307}, {80.0f, 497}, {100.0f, 520},
                        {203.0f, 594}, {1000.0f, 769}, {4000.0f, 923}, {10000.0f, 1023}};
    const int w = 8, h = 8;
    const std::vector<Half4> white(static_cast<size_t>(w) * h, geo::ToHalf4(Vec3(1.0f), 1.0f));
    const std::vector<uint32_t> noUi(white.size(), 0u);
    for (const G& g : golden)
    {
        const EncodeRun run = RunEncode(VK_FORMAT_A2B10G10R10_UNORM_PACK32, w, h, white, noUi,
                                        {OutputEncoding::Hdr10, g.nits, g.nits});
        ASSERT_FALSE(run.packed.empty());
        const uint32_t p = run.packed[0];
        EXPECT_EQ(p & 0x3FFu, g.code) << g.nits << " nits";
        EXPECT_EQ((p >> 10) & 0x3FFu, g.code) << g.nits << " nits";
        EXPECT_EQ((p >> 20) & 0x3FFu, g.code) << g.nits << " nits";
    }
}

// A half-covered UI pixel: premultiplied UI at its white over the scene at paper white, in
// nits, through the hardware sRGB decode of the UI layer (scRGB, fp16). The decode of an
// 8-bit sRGB texel need not match the CPU's transfer function exactly: allowed is a quarter
// of the 8-bit step at that code (far below what the UI layer resolves anyway), on top of
// the fp16 rounding of the output.
TEST(GpuDisplay, UiLayerComposesAtItsWhiteLevel)
{
    REQUIRE_GPU_DISPLAY();
    const int w = 16, h = 16;
    const std::vector<Half4> scene(static_cast<size_t>(w) * h, geo::ToHalf4(Vec3(0.5f, 0.25f, 1.0f), 1.0f));
    std::vector<uint32_t> ui(scene.size(), 0u);
    const uint32_t codes[3] = {0x80u, 0x40u, 0x20u};   // R, G, B
    for (size_t i = 0; i < ui.size(); ++i)
        ui[i] = (static_cast<uint32_t>(i % 256) << 24) | (codes[0] << 16) | (codes[1] << 8) | codes[2];
    const OutputEncodeParams p{OutputEncoding::ScRgb, 300.0f, 120.0f};
    const EncodeRun run = RunEncode(VK_FORMAT_R16G16B16A16_SFLOAT, w, h, scene, ui, p);
    ASSERT_FALSE(run.halfs.empty());
    for (size_t i = 0; i < ui.size(); ++i)
    {
        const post::float3 want = post::ComposeAndEncode(HalfRgb(scene[i]), UiLinear(ui[i]), p.sceneWhite, p.uiWhite,
                                                         post::kEncodeScRgb);
        const post::float3 got = HalfRgb(run.halfs[i]);
        for (int ch = 0; ch < 3; ++ch)
        {
            const float c = static_cast<float>(codes[ch]);
            const float step = post::DitherSrgbDecode((c + 0.25f) / 255.0f) - post::DitherSrgbDecode(c / 255.0f);
            const float tol = step * p.uiWhite / post::kScRgbWhiteNits + std::ldexp(std::fabs(want[ch]), -10) + 1e-6f;
            EXPECT_NEAR(got[ch], want[ch], tol) << "pixel " << i << " ch " << ch;
        }
    }
}

} // namespace
