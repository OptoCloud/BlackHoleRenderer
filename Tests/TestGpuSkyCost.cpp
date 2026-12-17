// TestGpuSkyCost.cpp - what StarfieldSky costs on the GPU, by part. Not a correctness test:
// it only runs with BHR_SKY_COST=1 and prints a table (a subsampled 1080p view per case; the
// time is scaled to the full image). The variants are Shaders/Tests/SkyCost*.hlsl, the real
// StarfieldSky with parts compiled out (SF_COST_* in Starfield.hlsli); subtracting neighbours
// gives the cost of the near stars, the hashed-grid walk, the far lattice, the band glow and the
// dust march. Same device context as the other GPU tests (Tests/GpuHarness.h).

#include "GpuHarness.h"

#include "Universe/NearStars.h"
#include <fmt/format.h>

#include <algorithm>
#include <bit>
#include <fstream>
#include <iterator>
#include <cstdlib>
#include <string>
#include <vector>

using namespace GpuHarness;

namespace {

struct Push
{
    uint32_t gridW, gridH, stride, fullW;
    float    gamma, lookAngle;
    uint32_t originMode, seed;
    float    nearStars[4];
};
static_assert(sizeof(Push) == 48);

struct Variant { const char* name; const char* file; };
constexpr Variant kVariants[] = {{"full", "SkyCostFull"},       {"-near", "SkyCostNoNear"},     {"-walk", "SkyCostNoWalk"},
                                 {"-lattice", "SkyCostWalk"},
                                 {"glow", "SkyCostNoLattice"}, {"march", "SkyCostMarch"},   {"empty", "SkyCostEmpty"}};

class CostBench
{
public:
    explicit CostBench(GpuContext& gpu) : m_gpu(gpu), m_dev(gpu.Device())
    {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(gpu.Physical(), &props);
        m_period = props.limits.timestampPeriod;
        VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo dli{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        dli.bindingCount = 1; dli.pBindings = &b;
        vkCreateDescriptorSetLayout(m_dev, &dli, nullptr, &m_dsl);
        VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Push)};
        VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pli.setLayoutCount = 1; pli.pSetLayouts = &m_dsl; pli.pushConstantRangeCount = 1; pli.pPushConstantRanges = &pcr;
        vkCreatePipelineLayout(m_dev, &pli, nullptr, &m_pl);
        VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
        VkDescriptorPoolCreateInfo dpi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dpi.maxSets = 1; dpi.poolSizeCount = 1; dpi.pPoolSizes = &ps;
        vkCreateDescriptorPool(m_dev, &dpi, nullptr, &m_pool);
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = m_pool; ai.descriptorSetCount = 1; ai.pSetLayouts = &m_dsl;
        vkAllocateDescriptorSets(m_dev, &ai, &m_set);
        VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qi.queryType = VK_QUERY_TYPE_TIMESTAMP; qi.queryCount = 2;
        vkCreateQueryPool(m_dev, &qi, nullptr, &m_queries);
        VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        cpi.queueFamilyIndex = gpu.QueueFamily();
        vkCreateCommandPool(m_dev, &cpi, nullptr, &m_cmdPool);
        for (const Variant& v : kVariants) m_pipes.push_back(MakePipeline(v.file));
    }
    ~CostBench()
    {
        vkDeviceWaitIdle(m_dev);
        for (VkPipeline p : m_pipes) if (p) vkDestroyPipeline(m_dev, p, nullptr);
        m_gpu.Free(m_out);
        vkDestroyCommandPool(m_dev, m_cmdPool, nullptr);
        vkDestroyQueryPool(m_dev, m_queries, nullptr);
        vkDestroyDescriptorPool(m_dev, m_pool, nullptr);
        vkDestroyPipelineLayout(m_dev, m_pl, nullptr);
        vkDestroyDescriptorSetLayout(m_dev, m_dsl, nullptr);
    }
    bool Ok() const { return std::all_of(m_pipes.begin(), m_pipes.end(), [](VkPipeline p) { return p != VK_NULL_HANDLE; }); }

    // Median of `reps` timed dispatches in ms (after one warm-up); < 0 on failure.
    double Time(size_t variant, const Push& push, int reps)
    {
        const VkDeviceSize bytes = sizeof(float) * 4ull * push.gridW * push.gridH;
        if (bytes > m_outBytes)
        {
            m_gpu.Free(m_out);
            m_out = m_gpu.MakeAddressBuffer(bytes);
            m_outBytes = bytes;
            VkDescriptorBufferInfo dbi{m_out.buf, 0, bytes};
            VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = m_set; w.descriptorCount = 1; w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; w.pBufferInfo = &dbi;
            vkUpdateDescriptorSets(m_dev, 1, &w, 0, nullptr);
        }
        std::vector<double> ms;
        for (int r = 0; r <= reps; ++r)
        {
            const double t = One(variant, push);
            if (t < 0.0) return -1.0;
            if (r > 0) ms.push_back(t);
        }
        std::sort(ms.begin(), ms.end());
        return ms[ms.size() / 2];
    }

private:
    VkPipeline MakePipeline(const char* name)
    {
        std::string baked = BHR_SHADER_TEST_SPV;
        const size_t slash = baked.find_last_of("/\\");
        baked = (slash == std::string::npos ? std::string() : baked.substr(0, slash + 1)) + name + ".spv";
        std::vector<char> spv;
        for (const std::string& path : {baked, std::string("Shaders/Tests/") + name + ".spv"})
        {
            std::ifstream f(path, std::ios::binary);
            if (f) { spv.assign(std::istreambuf_iterator<char>(f), {}); break; }
        }
        if (spv.empty() || spv.size() % 4) return VK_NULL_HANDLE;
        VkShaderModule mod = VK_NULL_HANDLE;
        VkShaderModuleCreateInfo smi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        smi.codeSize = spv.size(); smi.pCode = reinterpret_cast<const uint32_t*>(spv.data());
        if (vkCreateShaderModule(m_dev, &smi, nullptr, &mod) != VK_SUCCESS) return VK_NULL_HANDLE;
        VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; ci.stage.module = mod; ci.stage.pName = "main";
        ci.layout = m_pl;
        VkPipeline p = VK_NULL_HANDLE;
        if (vkCreateComputePipelines(m_dev, VK_NULL_HANDLE, 1, &ci, nullptr, &p) != VK_SUCCESS) p = VK_NULL_HANDLE;
        vkDestroyShaderModule(m_dev, mod, nullptr);
        return p;
    }

    double One(size_t variant, const Push& push)
    {
        VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cai.commandPool = m_cmdPool; cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cai.commandBufferCount = 1;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        vkAllocateCommandBuffers(m_dev, &cai, &cmd);
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd, &bi);
        vkCmdResetQueryPool(cmd, m_queries, 0, 2);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipes[variant]);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pl, 0, 1, &m_set, 0, nullptr);
        vkCmdPushConstants(cmd, m_pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Push), &push);
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, m_queries, 0);
        vkCmdDispatch(cmd, (push.gridW + 7) / 8, (push.gridH + 7) / 8, 1);
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, m_queries, 1);
        vkEndCommandBuffer(cmd);
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VkFence fence = VK_NULL_HANDLE;
        vkCreateFence(m_dev, &fi, nullptr, &fence);
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1; si.pCommandBuffers = &cmd;
        double result = -1.0;
        if (vkQueueSubmit(m_gpu.Queue(), 1, &si, fence) == VK_SUCCESS
            && vkWaitForFences(m_dev, 1, &fence, VK_TRUE, 20ull * 1000000000ull) == VK_SUCCESS)
        {
            uint64_t t[2] = {};
            if (vkGetQueryPoolResults(m_dev, m_queries, 0, 2, sizeof(t), t, sizeof(uint64_t),
                                      VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT) == VK_SUCCESS)
                result = 1e-6 * m_period * static_cast<double>(t[1] - t[0]);
        }
        vkDestroyFence(m_dev, fence, nullptr);
        vkFreeCommandBuffers(m_dev, m_cmdPool, 1, &cmd);
        return result;
    }

    GpuContext&      m_gpu;
    VkDevice         m_dev;
    float            m_period = 1.0f;
    VkDescriptorSetLayout m_dsl = VK_NULL_HANDLE;
    VkPipelineLayout m_pl = VK_NULL_HANDLE;
    VkDescriptorPool m_pool = VK_NULL_HANDLE;
    VkDescriptorSet  m_set = VK_NULL_HANDLE;
    VkQueryPool      m_queries = VK_NULL_HANDLE;
    VkCommandPool    m_cmdPool = VK_NULL_HANDLE;
    std::vector<VkPipeline> m_pipes;
    GpuContext::AddressBuffer m_out;
    VkDeviceSize     m_outBytes = 0;
};

} // namespace

// BHR_SKY_COST=1 BlackHoleTests --gtest_filter=GpuSkyCost*. BHR_SKY_COST_STRIDE (default 8)
// sets the subsampling; every dispatch stays far under the TDR limit at the default.
TEST(GpuSkyCost, PartsOfTheStarfield)
{
    REQUIRE_GPU();
    if (!std::getenv("BHR_SKY_COST")) GTEST_SKIP() << "set BHR_SKY_COST=1 to run the cost table";
    GpuContext& gpu = GpuContext::Get();
    const uint32_t stride = std::getenv("BHR_SKY_COST_STRIDE") ? static_cast<uint32_t>(std::atoi(std::getenv("BHR_SKY_COST_STRIDE"))) : 8u;

    // The generated stars of the solar neighbourhood, built as the app does (30 pc).
    bhr::universe::NearStarField field;
    bhr::universe::NearStarBuffer packed;
    const bhr::universe::Galaxy mw = bhr::universe::MilkyWay();
    field.Build(mw, bhr::DVec3(8200.0, 0.0, 20.0), bhr::universe::GalaxyToTier(mw), 30.0 + 2.0, bhr::universe::kNearStarBins, packed);
    auto nearBuf = gpu.MakeAddressBuffer(packed.ByteSize());
    if (!nearBuf.address) GTEST_SKIP() << "no bufferDeviceAddress";
    packed.Write(nearBuf.mapped);
    fmt::print("near stars in the 30 pc buffer: {}\n", packed.count);

    CostBench bench(gpu);
    ASSERT_TRUE(bench.Ok()) << "SkyCost*.spv not found";
    const uint32_t fullW = 1920, fullH = 1080;
    const double   scale = (double(fullW) * fullH) / (double((fullW + stride - 1) / stride) * ((fullH + stride - 1) / stride));
    const uint32_t gridW = (fullW + stride - 1) / stride, gridH = (fullH + stride - 1) / stride;
    const float    pi = 3.14159265f;
    struct Case { uint32_t origin; float gamma; float angle; };
    std::vector<Case> cases;
    for (float g : {1.0f, 10.0f, 100.0f, 1000.0f, 10000.0f})
        for (float a : {0.0f, 0.5f * pi, pi})
            cases.push_back({0, g, a});
    for (uint32_t o : {1u, 2u})
        for (float g : {1.0f, 1000.0f})
            for (float a : {0.0f, pi})
                cases.push_back({o, g, a});

    fmt::print("{:>6} {:>8} {:>6} |", "origin", "gamma", "angle");
    for (const Variant& v : kVariants) fmt::print(" {:>9}", v.name);
    fmt::print("  (ms per 1920x1080 frame, scaled from {}x{} samples)\n", gridW, gridH);
    for (const Case& c : cases)
    {
        Push p{gridW, gridH, stride, fullW, c.gamma, c.angle, c.origin, 1u,
               {30.0f, float(bhr::universe::kNearStarBins), std::bit_cast<float>(uint32_t(nearBuf.address & 0xffffffffull)),
                std::bit_cast<float>(uint32_t(nearBuf.address >> 32))}};
        fmt::print("{:>6} {:>8} {:>6.0f} |", c.origin, c.gamma, c.angle * 180.0f / pi);
        for (size_t v = 0; v < std::size(kVariants); ++v)
        {
            const double ms = bench.Time(v, p, 9);
            if (ms < 0.0) { fmt::print(" {:>9}", "FAIL"); continue; }
            fmt::print(" {:>9.2f}", ms * scale);
        }
        fmt::print("\n");
    }
    gpu.Free(nearBuf);
}
