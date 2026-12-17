// GpuHarness.h - the headless Vulkan compute context and the independent reference
// formulas shared by the GPU shader tests (Tests/TestGpuShaders.cpp, Tests/TestGpuIntegrator.cpp).
//
// Moved out of TestGpuShaders.cpp unchanged (inline, one device for the whole test binary).
// Runs Shaders/Tests/ShaderTests.hlsl (fp64) or ShaderTestsF32.hlsl (fp32) kernels selected by
// a TEST_* code. See docs/Testing.md, "The GPU shader harness".
#pragma once

#include <vulkan/vulkan.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace GpuHarness {

constexpr double kPi = 3.14159265358979323846;

// Kernel ids and ray outcomes: the very files the shaders include.
#include "../Shaders/Tests/TestCodes.hlsli"
#include "../Shaders/BlackHole/Codes.hlsli"

using D4 = std::array<double, 4>;
struct In  { D4 v[4] = {}; };
struct Out { D4 v[8] = {}; };

// ==========================================================================
// Headless Vulkan compute context
// ==========================================================================
class GpuContext
{
public:
    static GpuContext& Get()
    {
        static GpuContext ctx;
        return ctx;
    }
    bool               Ok() const        { return m_ok; }
    const std::string& Why() const       { return m_why; }
    const std::string& DeviceName() const { return m_deviceName; }

    // The device itself, for tests that build their own passes (images, other shaders).
    VkInstance       Instance() const    { return m_inst; }
    VkPhysicalDevice Physical() const    { return m_phys; }
    VkDevice         Device() const      { return m_dev; }
    VkQueue          Queue() const       { return m_queue; }
    uint32_t         QueueFamily() const { return m_qf; }

    // A host-visible storage buffer a kernel reads by device address (vk::RawBufferLoad);
    // address 0 when the device has no bufferDeviceAddress feature.
    struct AddressBuffer { VkBuffer buf = VK_NULL_HANDLE; VkDeviceMemory mem = VK_NULL_HANDLE; void* mapped = nullptr; VkDeviceAddress address = 0; };
    AddressBuffer MakeAddressBuffer(VkDeviceSize bytes)
    {
        AddressBuffer b;
        if (!m_hasBda) return b;
        VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bci.size = bytes; bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
        Check(vkCreateBuffer(m_dev, &bci, nullptr, &b.buf), "vkCreateBuffer");
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(m_dev, b.buf, &req);
        VkMemoryAllocateFlagsInfo flags{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
        flags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        mai.pNext = &flags; mai.allocationSize = req.size; mai.memoryTypeIndex = HostMemoryType(req.memoryTypeBits);
        Check(vkAllocateMemory(m_dev, &mai, nullptr, &b.mem), "vkAllocateMemory");
        vkBindBufferMemory(m_dev, b.buf, b.mem, 0);
        vkMapMemory(m_dev, b.mem, 0, bytes, 0, &b.mapped);
        VkBufferDeviceAddressInfo ai{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
        ai.buffer = b.buf;
        b.address = vkGetBufferDeviceAddress(m_dev, &ai);
        return b;
    }
    void Free(AddressBuffer& b)
    {
        if (!b.buf) return;
        vkUnmapMemory(m_dev, b.mem);
        vkDestroyBuffer(m_dev, b.buf, nullptr);
        vkFreeMemory(m_dev, b.mem, nullptr);
        b = {};
    }

    // f32 = run the single-precision build of the kernels (ShaderTestsF32.spv).
    std::vector<Out> Run(uint32_t test, const std::vector<In>& in, bool f32 = false)
    {
        std::vector<Out> out(in.size());
        if (!m_ok || in.empty()) return out;
        const VkDeviceSize inBytes  = sizeof(In) * in.size();
        const VkDeviceSize outBytes = sizeof(Out) * in.size();
        Buf bi = MakeBuffer(inBytes), bo = MakeBuffer(outBytes);
        std::memcpy(bi.mapped, in.data(), inBytes);
        std::memset(bo.mapped, 0, outBytes);

        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = m_descPool; ai.descriptorSetCount = 1; ai.pSetLayouts = &m_dsl;
        VkDescriptorSet set = VK_NULL_HANDLE;
        Check(vkAllocateDescriptorSets(m_dev, &ai, &set), "vkAllocateDescriptorSets");
        VkDescriptorBufferInfo dbi[2] = {{bi.buf, 0, inBytes}, {bo.buf, 0, outBytes}};
        VkWriteDescriptorSet w[2]{};
        for (uint32_t b = 0; b < 2; ++b)
        {
            w[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[b].dstSet = set; w[b].dstBinding = b; w[b].descriptorCount = 1;
            w[b].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; w[b].pBufferInfo = &dbi[b];
        }
        vkUpdateDescriptorSets(m_dev, 2, w, 0, nullptr);

        VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cai.commandPool = m_cmdPool; cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cai.commandBufferCount = 1;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        Check(vkAllocateCommandBuffers(m_dev, &cai, &cmd), "vkAllocateCommandBuffers");
        VkCommandBufferBeginInfo bi2{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi2.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd, &bi2);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, f32 ? m_pipeF32 : m_pipe);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pl, 0, 1, &set, 0, nullptr);
        const uint32_t pc[4] = {test, static_cast<uint32_t>(in.size()), 0u, 0u};
        vkCmdPushConstants(cmd, m_pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), pc);
        vkCmdDispatch(cmd, static_cast<uint32_t>((in.size() + 63) / 64), 1, 1);
        VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0,
                             1, &mb, 0, nullptr, 0, nullptr);
        vkEndCommandBuffer(cmd);

        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VkFence fence = VK_NULL_HANDLE;
        vkCreateFence(m_dev, &fi, nullptr, &fence);
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1; si.pCommandBuffers = &cmd;
        Check(vkQueueSubmit(m_queue, 1, &si, fence), "vkQueueSubmit");
        const VkResult wr = vkWaitForFences(m_dev, 1, &fence, VK_TRUE, 60ull * 1000000000ull);
        Check(wr, "vkWaitForFences (device lost / timeout?)");
        std::memcpy(out.data(), bo.mapped, outBytes);

        vkDestroyFence(m_dev, fence, nullptr);
        vkFreeCommandBuffers(m_dev, m_cmdPool, 1, &cmd);
        vkResetDescriptorPool(m_dev, m_descPool, 0);
        FreeBuffer(bi);
        FreeBuffer(bo);
        return out;
    }

    ~GpuContext()
    {
        if (m_dev)
        {
            vkDeviceWaitIdle(m_dev);
            if (m_pipe)     vkDestroyPipeline(m_dev, m_pipe, nullptr);
            if (m_pipeF32)  vkDestroyPipeline(m_dev, m_pipeF32, nullptr);
            if (m_pl)       vkDestroyPipelineLayout(m_dev, m_pl, nullptr);
            if (m_dsl)      vkDestroyDescriptorSetLayout(m_dev, m_dsl, nullptr);
            if (m_descPool) vkDestroyDescriptorPool(m_dev, m_descPool, nullptr);
            if (m_cmdPool)  vkDestroyCommandPool(m_dev, m_cmdPool, nullptr);
            vkDestroyDevice(m_dev, nullptr);
        }
        if (m_inst) vkDestroyInstance(m_inst, nullptr);
    }

private:
    struct Buf { VkBuffer buf = VK_NULL_HANDLE; VkDeviceMemory mem = VK_NULL_HANDLE; void* mapped = nullptr; };

    GpuContext() { m_ok = Init(); }

    static void Check(VkResult r, const char* what)
    {
        if (r != VK_SUCCESS)
            throw std::runtime_error(std::string(what) + " failed (VkResult " + std::to_string(r) + ")");
    }

    bool Fail(const std::string& why) { m_why = why; return false; }

    bool Init()
    {
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = "BlackHoleGpuTests"; app.apiVersion = VK_API_VERSION_1_3;
        VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ici.pApplicationInfo = &app;
        if (vkCreateInstance(&ici, nullptr, &m_inst) != VK_SUCCESS) return Fail("no Vulkan 1.3 instance");

        uint32_t n = 0;
        vkEnumeratePhysicalDevices(m_inst, &n, nullptr);
        std::vector<VkPhysicalDevice> devs(n);
        vkEnumeratePhysicalDevices(m_inst, &n, devs.data());
        const char* want = std::getenv("BHR_TEST_GPU");
        int bestScore = -1;
        for (VkPhysicalDevice d : devs)
        {
            VkPhysicalDeviceProperties p{};
            VkPhysicalDeviceFeatures   f{};
            vkGetPhysicalDeviceProperties(d, &p);
            vkGetPhysicalDeviceFeatures(d, &f);
            if (!f.shaderFloat64 || p.apiVersion < VK_API_VERSION_1_3) continue;
            if (want && std::string(p.deviceName).find(want) == std::string::npos) continue;
            const int score = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3
                            : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2 : 1;
            if (score > bestScore) { bestScore = score; m_phys = d; m_deviceName = p.deviceName; }
        }
        if (!m_phys) return Fail(want ? std::string("no Vulkan 1.3 fp64 device matching BHR_TEST_GPU=") + want
                                      : "no Vulkan 1.3 device with shaderFloat64");

        uint32_t qn = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(m_phys, &qn, nullptr);
        std::vector<VkQueueFamilyProperties> qf(qn);
        vkGetPhysicalDeviceQueueFamilyProperties(m_phys, &qn, qf.data());
        m_qf = UINT32_MAX;
        for (uint32_t i = 0; i < qn; ++i)
            if (qf[i].queueFlags & VK_QUEUE_COMPUTE_BIT) { m_qf = i; break; }
        if (m_qf == UINT32_MAX) return Fail("no compute queue");

        VkPhysicalDeviceFeatures supported{};
        vkGetPhysicalDeviceFeatures(m_phys, &supported);
        VkPhysicalDeviceFeatures feats{};
        feats.shaderFloat64 = VK_TRUE;
        feats.shaderInt64   = supported.shaderInt64;
        const float prio = 1.0f;
        VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        qci.queueFamilyIndex = m_qf; qci.queueCount = 1; qci.pQueuePriorities = &prio;
        VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        VkPhysicalDeviceVulkan12Features has12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceFeatures2 has2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        has2.pNext = &has12;
        vkGetPhysicalDeviceFeatures2(m_phys, &has2);
        m_hasBda = has12.bufferDeviceAddress == VK_TRUE;
        VkPhysicalDeviceVulkan12Features want12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        want12.bufferDeviceAddress = has12.bufferDeviceAddress;
        VkPhysicalDeviceVulkan13Features want13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        want13.synchronization2 = VK_TRUE;                  // required of every 1.3 device
        want13.maintenance4 = VK_TRUE;                      // also required; ComputePass relies on it
        want12.pNext = &want13;
        dci.pNext = &want12;
        dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci; dci.pEnabledFeatures = &feats;
        if (vkCreateDevice(m_phys, &dci, nullptr, &m_dev) != VK_SUCCESS) return Fail("vkCreateDevice failed");
        vkGetDeviceQueue(m_dev, m_qf, 0, &m_queue);

        VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        cpi.queueFamilyIndex = m_qf; cpi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        vkCreateCommandPool(m_dev, &cpi, nullptr, &m_cmdPool);

        // SPIR-V: the build tree path baked in at configure time, else beside the exe's cwd.
        auto loadModule = [&](const char* fileName, VkShaderModule& mod) -> bool {
            std::string baked = BHR_SHADER_TEST_SPV;                    // .../ShaderTests.spv
            const size_t slash = baked.find_last_of("/\\");
            baked = (slash == std::string::npos ? std::string() : baked.substr(0, slash + 1)) + fileName;
            std::vector<char> spv;
            for (const std::string& path : {baked, std::string("Shaders/Tests/") + fileName})
            {
                std::ifstream f(path, std::ios::binary);
                if (f) { spv.assign(std::istreambuf_iterator<char>(f), {}); break; }
            }
            if (spv.empty() || spv.size() % 4) return Fail(std::string(fileName) + " not found (" + baked + ")");
            VkShaderModuleCreateInfo smi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            smi.codeSize = spv.size(); smi.pCode = reinterpret_cast<const uint32_t*>(spv.data());
            if (vkCreateShaderModule(m_dev, &smi, nullptr, &mod) != VK_SUCCESS) return Fail("vkCreateShaderModule failed");
            return true;
        };
        VkShaderModule mod = VK_NULL_HANDLE, modF32 = VK_NULL_HANDLE;
        if (!loadModule("ShaderTests.spv", mod) || !loadModule("ShaderTestsF32.spv", modF32)) return false;

        VkDescriptorSetLayoutBinding b[2]{};
        for (uint32_t i = 0; i < 2; ++i)
        {
            b[i].binding = i; b[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            b[i].descriptorCount = 1; b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        VkDescriptorSetLayoutCreateInfo dli{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        dli.bindingCount = 2; dli.pBindings = b;
        vkCreateDescriptorSetLayout(m_dev, &dli, nullptr, &m_dsl);
        VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
        VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pli.setLayoutCount = 1; pli.pSetLayouts = &m_dsl; pli.pushConstantRangeCount = 1; pli.pPushConstantRanges = &pcr;
        vkCreatePipelineLayout(m_dev, &pli, nullptr, &m_pl);
        VkComputePipelineCreateInfo cpci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        cpci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; cpci.stage.module = mod; cpci.stage.pName = "main";
        cpci.layout = m_pl;
        VkResult pr = vkCreateComputePipelines(m_dev, VK_NULL_HANDLE, 1, &cpci, nullptr, &m_pipe);
        cpci.stage.module = modF32;
        if (pr == VK_SUCCESS) pr = vkCreateComputePipelines(m_dev, VK_NULL_HANDLE, 1, &cpci, nullptr, &m_pipeF32);
        vkDestroyShaderModule(m_dev, mod, nullptr);
        vkDestroyShaderModule(m_dev, modF32, nullptr);
        if (pr != VK_SUCCESS) return Fail("vkCreateComputePipelines failed");

        VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2};
        VkDescriptorPoolCreateInfo dpi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dpi.maxSets = 1; dpi.poolSizeCount = 1; dpi.pPoolSizes = &ps;
        vkCreateDescriptorPool(m_dev, &dpi, nullptr, &m_descPool);
        return true;
    }

    uint32_t HostMemoryType(uint32_t bits) const
    {
        VkPhysicalDeviceMemoryProperties mp{};
        vkGetPhysicalDeviceMemoryProperties(m_phys, &mp);
        const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        for (uint32_t i = 0; i < mp.memoryTypeCount; ++i)
            if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
        throw std::runtime_error("no host-visible coherent memory type");
    }

    Buf MakeBuffer(VkDeviceSize bytes)
    {
        Buf b;
        VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bci.size = bytes; bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        Check(vkCreateBuffer(m_dev, &bci, nullptr, &b.buf), "vkCreateBuffer");
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(m_dev, b.buf, &req);
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        mai.allocationSize = req.size; mai.memoryTypeIndex = HostMemoryType(req.memoryTypeBits);
        Check(vkAllocateMemory(m_dev, &mai, nullptr, &b.mem), "vkAllocateMemory");
        vkBindBufferMemory(m_dev, b.buf, b.mem, 0);
        vkMapMemory(m_dev, b.mem, 0, bytes, 0, &b.mapped);
        return b;
    }

    void FreeBuffer(Buf& b)
    {
        vkUnmapMemory(m_dev, b.mem);
        vkDestroyBuffer(m_dev, b.buf, nullptr);
        vkFreeMemory(m_dev, b.mem, nullptr);
    }

    bool             m_ok = false;
    bool             m_hasBda = false;
    std::string      m_why, m_deviceName;
    VkInstance       m_inst = VK_NULL_HANDLE;
    VkPhysicalDevice m_phys = VK_NULL_HANDLE;
    VkDevice         m_dev  = VK_NULL_HANDLE;
    VkQueue          m_queue = VK_NULL_HANDLE;
    uint32_t         m_qf = 0;
    VkCommandPool    m_cmdPool = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_dsl = VK_NULL_HANDLE;
    VkPipelineLayout m_pl = VK_NULL_HANDLE;
    VkPipeline       m_pipe = VK_NULL_HANDLE;
    VkPipeline       m_pipeF32 = VK_NULL_HANDLE;   // same kernels, `double` = float
    VkDescriptorPool m_descPool = VK_NULL_HANDLE;
};

#define REQUIRE_GPU()                                                              \
    do {                                                                           \
        if (!GpuHarness::GpuContext::Get().Ok()) GTEST_SKIP() << GpuHarness::GpuContext::Get().Why();      \
    } while (0)

// ==========================================================================
// Independent reference formulas (Kerr-Schild, spin along +z, G = c = 1)
//   g_{mu nu} = eta + f l_mu l_nu,  g^{mu nu} = eta - f l^mu l^nu,
//   r^2 = (rho^2 - a^2 + sqrt((rho^2 - a^2)^2 + 4 a^2 z^2)) / 2,
//   f = 2 M r^3 / (r^4 + a^2 z^2),
//   l_mu = (1, (r x + a y)/(r^2+a^2), (r y - a x)/(r^2+a^2), z/r), l^mu = (-1, same).
// ==========================================================================
struct RefKS { double r = 0, f = 0; D4 lup{}, ldn{}; };

inline RefKS EvalRef(double x, double y, double z, double M, double a)
{
    RefKS k;
    const double A  = x * x + y * y + z * z - a * a;
    const double S  = std::sqrt(A * A + 4.0 * a * a * z * z);
    // A < 0 (inside the ring's radius, near the plane): A + S cancels; use the conjugate form.
    const double r2 = (A >= 0.0) ? 0.5 * (A + S) : (S - A > 0.0 ? 2.0 * a * a * z * z / (S - A) : 0.0);
    k.r = std::sqrt(std::max(r2, 0.0));
    const double r = k.r;
    k.f = 2.0 * M * r2 * r / (r2 * r2 + a * a * z * z);
    const double w = r2 + a * a;
    const double lx = (r * x + a * y) / w, ly = (r * y - a * x) / w, lz = z / r;
    k.lup = {-1.0, lx, ly, lz};
    k.ldn = { 1.0, lx, ly, lz};
    return k;
}

inline double Eta(const D4& u, const D4& v) { return -u[0] * v[0] + u[1] * v[1] + u[2] * v[2] + u[3] * v[3]; }
inline double Sum(const D4& u, const D4& v) { return u[0] * v[0] + u[1] * v[1] + u[2] * v[2] + u[3] * v[3]; }

// 1/2 g^{mu nu} P_mu P_nu
inline double HRef(double x, double y, double z, const D4& P, double M, double a)
{
    const RefKS k = EvalRef(x, y, z, M, a);
    const double lp = Sum(k.lup, P);
    return 0.5 * (Eta(P, P) - k.f * lp * lp);
}
// g_{mu nu} u^mu v^nu
inline double DotRef(const RefKS& k, const D4& u, const D4& v) { return Eta(u, v) + k.f * Sum(k.ldn, u) * Sum(k.ldn, v); }

inline double Horizon(double M, double a) { return M + std::sqrt(std::max(M * M - a * a, 0.0)); }

// Conserved quantities of a covariant momentum P at KS position (x,y,z).
// E = -P_t, L = x P_y - y P_x (d/dphi = -y d/dx + x d/dy), and the Carter constant
// Q = p_theta^2 + cos^2(theta) (L^2 / sin^2(theta) - a^2 E^2) with
// p_theta = P_i dx^i/dtheta = cot(theta) (x P_x + y P_y) - r sin(theta) P_z
// (the KS <-> BL map shifts t and phi by functions of r only, so p_theta is the BL one).
struct Conserved { double E, L, Q; };
inline Conserved ConservedOf(double x, double y, double z, const D4& P, double M, double a)
{
    const double r  = EvalRef(x, y, z, M, a).r;
    const double c  = z / r;
    const double s2 = std::max(1.0 - c * c, 1e-300);
    const double s  = std::sqrt(s2);
    const double E  = -P[0];
    const double L  = x * P[2] - y * P[1];
    const double pth = (c / s) * (x * P[1] + y * P[2]) - r * s * P[3];
    return {E, L, pth * pth + c * c * (L * L / s2 - a * a * E * E)};
}

// Radial potential (E = 1): R(r) = (r^2 + a^2 - a lambda)^2 - Delta (eta + (lambda - a)^2).
// An ingoing ray at r0 turns around (escapes) iff R < 0 somewhere in (r_+, r0).
// Returns +1 escape, 0 capture, -1 too close to the separatrix to call.
inline int AnalyticFate(double r0, double lambda, double eta, double M, double a)
{
    auto fate = [&](double lam, double et) {
        const double rp = Horizon(M, a);
        const int    N  = 4000;
        for (int i = 0; i <= N; ++i)
        {
            const double r = rp * std::pow(r0 / rp, static_cast<double>(i) / N);
            const double D = r * r - 2.0 * M * r + a * a;
            const double t = r * r + a * a - a * lam;
            if (t * t - D * (et + (lam - a) * (lam - a)) < 0.0) return 1;
        }
        return 0;
    };
    const int f0 = fate(lambda, eta);
    const double dl = 2e-3 * (std::abs(lambda) + 1.0), de = 2e-3 * (std::abs(eta) + 1.0);
    if (fate(lambda + dl, eta) != f0 || fate(lambda - dl, eta) != f0 ||
        fate(lambda, eta + de) != f0 || fate(lambda, std::max(eta - de, 0.0)) != f0)
        return -1;
    return f0;
}

inline In CamIn(double x, double y, double z, double M, double dx, double dy, double dz, double a)
{
    In in;
    in.v[0] = {x, y, z, M};
    in.v[1] = {dx, dy, dz, a};
    return in;
}

inline void RandomUnit(std::mt19937_64& rng, double& x, double& y, double& z)
{
    std::normal_distribution<double> n(0.0, 1.0);
    do { x = n(rng); y = n(rng); z = n(rng); } while (x * x + y * y + z * z < 1e-6);
    const double l = std::sqrt(x * x + y * y + z * z);
    x /= l; y /= l; z /= l;
}


} // namespace GpuHarness
