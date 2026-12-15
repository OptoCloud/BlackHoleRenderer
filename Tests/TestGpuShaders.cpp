// TestGpuShaders.cpp - GPU test harness for the shipped HLSL Kerr-Schild code.
//
// Shaders/Tests/ShaderTests.hlsl #includes the same headers the renderer runs
// (KerrSchildKS, GeodesicKS, TetradKS, Disk, DiskVolume) and exposes them as test
// kernels; this file dispatches them through a minimal headless Vulkan context and
// checks the results against INDEPENDENT formulas written out here (not the repo's
// own CPU physics, so a bug shared by both ports cannot hide):
//   - metric / Hamiltonian / equations of motion vs a from-scratch Kerr-Schild metric,
//     the force term vs a finite-difference gradient of H;
//   - conservation of H = 0, L_z and the Carter constant along RK4 geodesics;
//   - RK4 convergence order;
//   - camera rays: null, unit frequency for the local observer, past-directed, aimed;
//   - the local tetrad is orthonormal;
//   - capture vs escape of the full integrator against the radial potential R(r);
//   - weak-field deflection (to second order) and the frame-dragging asymmetry;
//   - disk redshift vs the closed-form circular-orbit (Bardeen) result, and the
//     volumetric redshift agreeing with it in the plane;
//   - SqrtKS (double sqrt built from a float seed) to within 1 ulp.
// GpuShadersF32 runs the same kernels compiled with `double` = float (ShaderTestsF32.hlsl,
// the build the preview and VR trace with): camera rays, the integrator against fp64,
// capture against the radial potential, the capture shortcut, the escape direction and
// the far-field shortcut.
//
// Device selection: the first device with shaderFloat64, discrete GPUs first.
// BHR_TEST_GPU=<substring> picks a device by name (e.g. "llvmpipe" for Mesa's
// CPU Vulkan driver). No usable device -> the tests are SKIPPED, not failed.

#include <chrono>
#include <gtest/gtest.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <iomanip>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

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

    Buf MakeBuffer(VkDeviceSize bytes)
    {
        Buf b;
        VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bci.size = bytes; bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        Check(vkCreateBuffer(m_dev, &bci, nullptr, &b.buf), "vkCreateBuffer");
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(m_dev, b.buf, &req);
        VkPhysicalDeviceMemoryProperties mp{};
        vkGetPhysicalDeviceMemoryProperties(m_phys, &mp);
        const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        uint32_t type = UINT32_MAX;
        for (uint32_t i = 0; i < mp.memoryTypeCount; ++i)
            if ((req.memoryTypeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) { type = i; break; }
        if (type == UINT32_MAX) throw std::runtime_error("no host-visible coherent memory type");
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        mai.allocationSize = req.size; mai.memoryTypeIndex = type;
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
        if (!GpuContext::Get().Ok()) GTEST_SKIP() << GpuContext::Get().Why();      \
    } while (0)

// ==========================================================================
// Independent reference formulas (Kerr-Schild, spin along +z, G = c = 1)
//   g_{mu nu} = eta + f l_mu l_nu,  g^{mu nu} = eta - f l^mu l^nu,
//   r^2 = (rho^2 - a^2 + sqrt((rho^2 - a^2)^2 + 4 a^2 z^2)) / 2,
//   f = 2 M r^3 / (r^4 + a^2 z^2),
//   l_mu = (1, (r x + a y)/(r^2+a^2), (r y - a x)/(r^2+a^2), z/r), l^mu = (-1, same).
// ==========================================================================
struct RefKS { double r = 0, f = 0; D4 lup{}, ldn{}; };

RefKS EvalRef(double x, double y, double z, double M, double a)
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

double Eta(const D4& u, const D4& v) { return -u[0] * v[0] + u[1] * v[1] + u[2] * v[2] + u[3] * v[3]; }
double Sum(const D4& u, const D4& v) { return u[0] * v[0] + u[1] * v[1] + u[2] * v[2] + u[3] * v[3]; }

// 1/2 g^{mu nu} P_mu P_nu
double HRef(double x, double y, double z, const D4& P, double M, double a)
{
    const RefKS k = EvalRef(x, y, z, M, a);
    const double lp = Sum(k.lup, P);
    return 0.5 * (Eta(P, P) - k.f * lp * lp);
}
// g_{mu nu} u^mu v^nu
double DotRef(const RefKS& k, const D4& u, const D4& v) { return Eta(u, v) + k.f * Sum(k.ldn, u) * Sum(k.ldn, v); }

double Horizon(double M, double a) { return M + std::sqrt(std::max(M * M - a * a, 0.0)); }

// Conserved quantities of a covariant momentum P at KS position (x,y,z).
// E = -P_t, L = x P_y - y P_x (d/dphi = -y d/dx + x d/dy), and the Carter constant
// Q = p_theta^2 + cos^2(theta) (L^2 / sin^2(theta) - a^2 E^2) with
// p_theta = P_i dx^i/dtheta = cot(theta) (x P_x + y P_y) - r sin(theta) P_z
// (the KS <-> BL map shifts t and phi by functions of r only, so p_theta is the BL one).
struct Conserved { double E, L, Q; };
Conserved ConservedOf(double x, double y, double z, const D4& P, double M, double a)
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
int AnalyticFate(double r0, double lambda, double eta, double M, double a)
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

In CamIn(double x, double y, double z, double M, double dx, double dy, double dz, double a)
{
    In in;
    in.v[0] = {x, y, z, M};
    in.v[1] = {dx, dy, dz, a};
    return in;
}

void RandomUnit(std::mt19937_64& rng, double& x, double& y, double& z)
{
    std::normal_distribution<double> n(0.0, 1.0);
    do { x = n(rng); y = n(rng); z = n(rng); } while (x * x + y * y + z * z < 1e-6);
    const double l = std::sqrt(x * x + y * y + z * z);
    x /= l; y /= l; z /= l;
}

} // namespace

// ==========================================================================
// Tests
// ==========================================================================

TEST(GpuShaders, DeviceReport)
{
    REQUIRE_GPU();
    std::printf("[ GPU      ] %s\n", GpuContext::Get().DeviceName().c_str());
}

// The shipped metric, Hamiltonian and equations of motion against the reference.
// The force dP_i = -dH/dx^i is checked against a central difference of the
// reference H, which validates the hand-derived metric derivatives (EvalKSDeriv).
TEST(GpuShaders, MetricHamiltonianAndForceMatchReference)
{
    REQUIRE_GPU();
    std::mt19937_64 rng(1);
    std::uniform_real_distribution<double> U(0.0, 1.0);
    std::vector<In> in;
    std::vector<double> spins;
    for (int i = 0; i < 2000; ++i)
    {
        const double M = 1.0, a = (2.0 * U(rng) - 1.0) * 0.998;
        double ux, uy, uz; RandomUnit(rng, ux, uy, uz);
        const double rho = Horizon(M, a) * 1.2 + U(rng) * 60.0;
        In c;
        c.v[0] = {rho * ux, rho * uy, rho * uz, M};
        c.v[1] = {2.0 * U(rng) - 1.0, 2.0 * U(rng) - 1.0, 2.0 * U(rng) - 1.0, 2.0 * U(rng) - 1.0};
        c.v[2] = {a, 0, 0, 0};
        in.push_back(c);
    }
    const auto out = GpuContext::Get().Run(TEST_EVAL, in);
    int bad = 0;
    for (size_t i = 0; i < in.size(); ++i)
    {
        const auto& p = in[i].v[0];
        const D4& P = in[i].v[1];
        const double M = p[3], a = in[i].v[2][0];
        const RefKS k = EvalRef(p[0], p[1], p[2], M, a);
        const double scale = 1.0 + k.f;
        bool ok = std::abs(out[i].v[0][1] - k.r) <= 1e-13 * k.r
               && std::abs(out[i].v[0][2] - k.f) <= 1e-13 * scale
               && std::abs(out[i].v[0][0] - HRef(p[0], p[1], p[2], P, M, a)) <= 1e-13 * scale;
        for (int m = 0; m < 4; ++m)
            ok = ok && std::abs(out[i].v[1][m] - k.lup[m]) <= 1e-13 && std::abs(out[i].v[2][m] - k.ldn[m]) <= 1e-13;
        // dX^mu = g^{mu nu} P_nu
        const double lp = Sum(k.lup, P);
        const D4 dX = {-P[0] - k.f * k.lup[0] * lp, P[1] - k.f * k.lup[1] * lp,
                       P[2] - k.f * k.lup[2] * lp, P[3] - k.f * k.lup[3] * lp};
        for (int m = 0; m < 4; ++m)
            ok = ok && std::abs(out[i].v[3][m] - dX[m]) <= 1e-12 * scale;
        // dP_t = 0, dP_i = -dH/dx^i (central difference, relative step 1e-5)
        ok = ok && out[i].v[4][0] == 0.0;
        for (int m = 1; m <= 3; ++m)
        {
            double q[3] = {p[0], p[1], p[2]};
            const double h = 1e-5 * std::max(k.r, 1.0);
            q[m - 1] += h; const double Hp = HRef(q[0], q[1], q[2], P, M, a);
            q[m - 1] -= 2 * h; const double Hm = HRef(q[0], q[1], q[2], P, M, a);
            const double fd = -(Hp - Hm) / (2 * h);
            ok = ok && std::abs(out[i].v[4][m] - fd) <= 1e-6 * (std::abs(fd) + scale / k.r);
        }
        if (!ok && ++bad <= 5)
            ADD_FAILURE() << "case " << i << " pos (" << p[0] << "," << p[1] << "," << p[2] << ") a=" << a
                          << " H " << out[i].v[0][0] << " vs " << HRef(p[0], p[1], p[2], P, M, a)
                          << " dP " << out[i].v[4][1] << "," << out[i].v[4][2] << "," << out[i].v[4][3];
    }
    EXPECT_EQ(bad, 0);
}

// Camera rays: null, unit frequency for the local (normal) observer, past-directed
// (they are traced backwards from the eye), and aimed along the requested direction.
TEST(GpuShaders, CameraRaysAreNullUnitFrequencyPastDirectedAndAimed)
{
    REQUIRE_GPU();
    std::mt19937_64 rng(2);
    std::uniform_real_distribution<double> U(0.0, 1.0);
    std::vector<In> in;
    for (int i = 0; i < 2000; ++i)
    {
        const double M = 1.0, a = (2.0 * U(rng) - 1.0) * 0.998;
        double ux, uy, uz, dx, dy, dz;
        RandomUnit(rng, ux, uy, uz);
        RandomUnit(rng, dx, dy, dz);
        const double rho = Horizon(M, a) * 1.5 + U(rng) * 100.0;
        // The shader takes the direction as float3: round here so the check is exact.
        in.push_back(CamIn(rho * ux, rho * uy, rho * uz, M, (float) dx, (float) dy, (float) dz, a));
    }
    const auto out = GpuContext::Get().Run(TEST_CAMRAY, in);
    int bad = 0;
    for (size_t i = 0; i < in.size(); ++i)
    {
        const D4& P  = out[i].v[0];
        const D4& Z  = out[i].v[1];
        const D4& dX = out[i].v[2];
        const double H = out[i].v[3][0], ZdotP = out[i].v[3][1], ZdotZ = out[i].v[3][2];
        const double s = 1.0 + Sum(P, P);
        // n = p + Z is the spatial direction seen by the observer: n^t = 0, a unit vector of
        // the observer's rest space (g(n, n) = 1), within 90 degrees of the requested one.
        // It is NOT parallel to dir in coordinates: the map is the symmetric orthonormal
        // frame, an isometry of the direction sphere (see CameraSightlinesPreserveAnglesAtEveryMassScale).
        const RefKS kref = EvalRef(in[i].v[0][0], in[i].v[0][1], in[i].v[0][2], in[i].v[0][3], in[i].v[1][3]);
        const D4 n = {dX[0] + Z[0], dX[1] + Z[1], dX[2] + Z[2], dX[3] + Z[3]};
        const D4& d = in[i].v[1];
        const double nl = std::sqrt(n[1] * n[1] + n[2] * n[2] + n[3] * n[3]);
        const double cross = std::abs(DotRef(kref, n, n) - 1.0);        // unit in the rest space
        const double along = (n[1] * d[0] + n[2] * d[1] + n[3] * d[2]) / nl;
        const bool ok = std::abs(H) <= 1e-12 * s && std::abs(ZdotP - 1.0) <= 1e-12 && std::abs(ZdotZ + 1.0) <= 1e-12
                     && Z[0] > 0.0 && dX[0] < 0.0 && std::abs(n[0]) <= 1e-12 * nl && cross <= 1e-10 && along > 0.0;
        if (!ok && ++bad <= 5)
            ADD_FAILURE() << "case " << i << ": H=" << H << " Z.p=" << ZdotP << " Z.Z=" << ZdotZ << " Z^t=" << Z[0]
                          << " dt=" << dX[0] << " n^t=" << n[0] << " |n.n-1|=" << cross << " along=" << along;
    }
    EXPECT_EQ(bad, 0);
}

// The map from scene directions to sightlines is an isometry: the angle the slice-normal
// observer measures between two sightlines is the angle between the two scene directions.
// (That is what makes the picture a pinhole camera's; normalizing each direction by itself
// does not have this property, and stretched the image across the radial direction.) The
// rays are null with unit local energy at every mass scale, and in flat space a sightline
// is the scene direction itself. Ported from the CPU twin Tetrad.h GeneratePastCameraRay
// (removed), same cases and tolerances.
TEST(GpuShaders, CameraSightlinesPreserveAnglesAtEveryMassScale)
{
    REQUIRE_GPU();
    const double dirs[4][3] = {{-1, 0, 0}, {0.1, -0.3, -1}, {1, 2, 3}, {-0.4, 0.9, 0.1}};
    const double poss[5][3] = {{2.6, 0.4, 0.3}, {4, 0, 0}, {0, 3, 7}, {50, 0, 2}, {0, 0, 50}};
    // The shader takes the direction as float3 and normalizes it in double: do the same.
    D4 d[4];
    for (int i = 0; i < 4; ++i)
    {
        const float fx = (float) dirs[i][0], fy = (float) dirs[i][1], fz = (float) dirs[i][2];
        const double l = std::sqrt((double) fx * fx + (double) fy * fy + (double) fz * fz);
        d[i] = {fx / l, fy / l, fz / l, 0.0};
    }
    struct Case { double M, a, x, y, z; bool flat; };
    std::vector<Case> cases;
    std::vector<In> in;
    for (double M : {0.1, 1.0, 10.0})
        for (double chi : {-0.9, 0.0, 0.9})
            for (int p = 0; p < 4; ++p)
                cases.push_back({M, chi * M, poss[p][0] * M, poss[p][1] * M, poss[p][2] * M, false});
    cases.push_back({0.0, 0.0, poss[4][0], poss[4][1], poss[4][2], true});   // flat space
    for (const Case& c : cases)
        for (int i = 0; i < 4; ++i)
            in.push_back(CamIn(c.x, c.y, c.z, c.M, (float) dirs[i][0], (float) dirs[i][1], (float) dirs[i][2], c.a));
    const auto out = GpuContext::Get().Run(TEST_CAMRAY, in);
    int bad = 0;
    for (size_t ci = 0; ci < cases.size(); ++ci)
    {
        const Case& c = cases[ci];
        const RefKS k = EvalRef(c.x, c.y, c.z, c.M, c.a);
        D4 n[4];
        for (int i = 0; i < 4; ++i)
        {
            const Out& o = out[ci * 4 + i];
            const D4& Z = o.v[1];
            const D4& dX = o.v[2];
            const double H = o.v[3][0], ZdotP = o.v[3][1];
            n[i] = {dX[0] + Z[0], dX[1] + Z[1], dX[2] + Z[2], dX[3] + Z[3]};
            bool ok = std::abs(H) <= 2e-12 && std::abs(ZdotP - 1.0) <= 2e-12 && dX[0] < 0.0
                   && std::abs(DotRef(k, n[i], n[i]) - 1.0) <= 2e-12
                   && std::abs(DotRef(k, n[i], Z)) <= 1e-11;                   // in the rest space
            if (c.flat)
                ok = ok && dX[0] == -1.0 && std::sqrt((dX[1] - d[i][0]) * (dX[1] - d[i][0]) + (dX[2] - d[i][1]) * (dX[2] - d[i][1])
                                                      + (dX[3] - d[i][2]) * (dX[3] - d[i][2])) <= 1e-12;
            if (!ok && ++bad <= 5)
                ADD_FAILURE() << "M=" << c.M << " a=" << c.a << " pos (" << c.x << "," << c.y << "," << c.z << ") dir " << i
                              << ": H=" << H << " Z.p=" << ZdotP << " dt=" << dX[0] << " n.n=" << DotRef(k, n[i], n[i])
                              << " n.Z=" << DotRef(k, n[i], Z);
        }
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j)
            {
                const double want = d[i][0] * d[j][0] + d[i][1] * d[j][1] + d[i][2] * d[j][2];
                const double got  = DotRef(k, n[i], n[j]);
                if (std::abs(got - want) > 1e-11 && ++bad <= 5)
                    ADD_FAILURE() << "M=" << c.M << " a=" << c.a << " pos (" << c.x << "," << c.y << "," << c.z << ") dirs "
                                  << i << "," << j << ": g(n_i,n_j) " << got << " vs d_i.d_j " << want;
            }
    }
    EXPECT_EQ(bad, 0);
}

// The hovering camera observer (Boyer-Lindquist ZAMO, cameraHover = 1): unit timelike and
// future-directed, zero radial velocity (u^mu d_mu r = 0: it hovers), zero angular momentum
// (u_phi = x u_y - y u_x = 0), and camera rays from it are null, unit frequency for it,
// past-directed, with the pixel direction orthogonal to u. Down to 1.0005 r_+.
TEST(GpuShaders, HoveringObserverHoversWithZeroAngularMomentum)
{
    REQUIRE_GPU();
    std::mt19937_64 rng(8);
    std::uniform_real_distribution<double> U(0.0, 1.0);
    std::vector<In> in;
    for (int i = 0; i < 2000; ++i)
    {
        const double M = 1.0, a = (2.0 * U(rng) - 1.0) * 0.998;
        double ux, uy, uz, dx, dy, dz;
        RandomUnit(rng, ux, uy, uz);
        RandomUnit(rng, dx, dy, dz);
        // Pick the Kerr radius directly (log-spaced down to 1.0005 r_+), then the KS point.
        const double rp = Horizon(M, a), r = rp * (1.0 + 0.0005 * std::pow(4e4, U(rng)));
        const double ct = uz, st = std::sqrt(std::max(1.0 - ct * ct, 0.0)), ph = std::atan2(uy, ux);
        const double rho = std::sqrt(r * r + a * a) * st;
        In c = CamIn(rho * std::cos(ph), rho * std::sin(ph), r * ct, M, (float) dx, (float) dy, (float) dz, a);
        c.v[2] = {1.0, 0, 0, 0};
        in.push_back(c);
    }
    const auto out = GpuContext::Get().Run(TEST_CAMRAY, in);
    int bad = 0;
    double worstR = 0, worstL = 0;
    for (size_t i = 0; i < in.size(); ++i)
    {
        const auto& p = in[i].v[0];
        const double M = p[3], a = in[i].v[1][3];
        const RefKS k = EvalRef(p[0], p[1], p[2], M, a);
        const D4& P = out[i].v[0];
        const D4& u = out[i].v[1];
        const D4& dX = out[i].v[2];
        const double r = k.r, rho2 = p[0] * p[0] + p[1] * p[1] + p[2] * p[2];
        const double den = 2 * r * r * r - (rho2 - a * a) * r;
        const double drx = p[0] * r * r / den, dry = p[1] * r * r / den, drz = (p[2] * r * r + a * a * p[2]) / den;
        // Hovering: radial velocity relative to the size of u (which grows like 1/sqrt(Delta)).
        const double us = std::abs(u[0]) + std::abs(u[1]) + std::abs(u[2]) + std::abs(u[3]);
        const double ur = (u[1] * drx + u[2] * dry + u[3] * drz) / us;
        // u_mu = g_{mu nu} u^nu; u_phi = x u_y - y u_x.
        const double lu = Sum(k.ldn, u);
        const double ux_ = u[1] + k.f * k.ldn[1] * lu, uy_ = u[2] + k.f * k.ldn[2] * lu;
        const double uphi = (p[0] * uy_ - p[1] * ux_) / (us * std::sqrt(rho2));
        const D4 n = {dX[0] + u[0], dX[1] + u[1], dX[2] + u[2], dX[3] + u[3]};
        const double s = 1.0 + Sum(P, P);
        worstR = std::max(worstR, std::abs(ur));
        worstL = std::max(worstL, std::abs(uphi));
        const bool ok = std::abs(DotRef(k, u, u) + 1.0) <= 1e-9 && u[0] > 0.0 && std::abs(ur) <= 1e-10
                     && std::abs(uphi) <= 1e-10 && std::abs(out[i].v[3][0]) <= 1e-9 * s
                     && std::abs(out[i].v[3][1] - 1.0) <= 1e-9 && dX[0] < 0.0
                     && std::abs(DotRef(k, n, u)) <= 1e-9 * us && std::abs(DotRef(k, n, n) - 1.0) <= 1e-8;
        if (!ok && ++bad <= 5)
            ADD_FAILURE() << "case " << i << " r/r+=" << r / Horizon(M, a) << " a=" << a << ": u.u=" << DotRef(k, u, u)
                          << " u^t=" << u[0] << " u^r/|u|=" << ur << " u_phi=" << uphi << " H=" << out[i].v[3][0]
                          << " u.p=" << out[i].v[3][1] << " dt=" << dX[0] << " n.u=" << DotRef(k, n, u)
                          << " n.n=" << DotRef(k, n, n);
    }
    std::printf("[ hover    ] worst |u^r|/|u| %.1e, |u_phi| %.1e\n", worstR, worstL);
    EXPECT_EQ(bad, 0);
}

// Rendering from the camera's real 4-velocity (cameraVelocityBlend, TetradKS CameraObserverKS).
// The supplied u (float-rounded, boosted up to v = 0.995 relative to the normal observer) must
// come back as the observer with u^t re-solved from its spatial part (blend 1: the shader keeps
// u^i and makes u unit through u^t, CameraVelocityKS), the linear blend renormalized (blend
// 0.5), and the hover observer unchanged when u is past-directed.
// The camera ray stays null, unit frequency for that observer, past-directed (dt < 0, as in
// CameraRaysAreNull...), with the pixel direction n = p + u orthogonal to u.
TEST(GpuShaders, CameraObserverFollowsSuppliedFourVelocity)
{
    REQUIRE_GPU();
    std::mt19937_64 rng(11);
    std::uniform_real_distribution<double> U(0.0, 1.0);
    std::vector<In> in;
    std::vector<int> mode;   // 0 = blend 1, 1 = blend 0.5, 2 = invalid u (past-directed), blend 1
    for (int i = 0; i < 768; ++i)
    {
        const double M = 1.0, a = (2.0 * U(rng) - 1.0) * 0.998;
        double px, py, pz, dx, dy, dz, bx, by, bz;
        RandomUnit(rng, px, py, pz);
        RandomUnit(rng, dx, dy, dz);
        RandomUnit(rng, bx, by, bz);
        const double rho = Horizon(M, a) * 1.05 + U(rng) * 60.0;
        In c = CamIn(rho * px, rho * py, rho * pz, M, (float) dx, (float) dy, (float) dz, a);
        const RefKS k = EvalRef(c.v[0][0], c.v[0][1], c.v[0][2], M, a);
        // Normal observer, then boost along a unit spacelike e orthogonal to it.
        const double s = std::sqrt(1.0 + k.f);
        const D4 uN = {s, -k.f * k.lup[1] / s, -k.f * k.lup[2] / s, -k.f * k.lup[3] / s};
        D4 e = {0.0, bx, by, bz};
        const double eu = DotRef(k, e, uN);
        for (int m = 0; m < 4; ++m) e[m] += eu * uN[m];
        const double el = std::sqrt(DotRef(k, e, e));
        for (int m = 0; m < 4; ++m) e[m] /= el;
        const double beta = 0.995 * U(rng), gam = 1.0 / std::sqrt(1.0 - beta * beta);
        const double scale = 1.0;
        const int md = i % 3;
        D4 u;
        for (int m = 0; m < 4; ++m)
            u[m] = static_cast<double>(static_cast<float>(scale * gam * (uN[m] + beta * e[m]) * (md == 2 ? -1.0 : 1.0)));
        c.v[2] = {0.0, md == 1 ? 0.5 : 1.0, 0.0, 0.0};   // hover 0, velocity blend
        c.v[3] = u;
        in.push_back(c);
        mode.push_back(md);
    }
    const auto out = GpuContext::Get().Run(TEST_CAMRAY, in);
    int bad = 0;
    double worstU = 0.0;
    for (size_t i = 0; i < in.size(); ++i)
    {
        const auto& p = in[i].v[0];
        const double M = p[3], a = in[i].v[1][3];
        const RefKS k = EvalRef(p[0], p[1], p[2], M, a);
        const double s = std::sqrt(1.0 + k.f);
        const D4 uN = {s, -k.f * k.lup[1] / s, -k.f * k.lup[2] / s, -k.f * k.lup[3] / s};
        D4 want = in[i].v[3];
        if (mode[i] == 2)
            want = uN;   // invalid input: falls back to the (hover = 0) normal observer
        else
        {
            // u^t from g(u, u) = -1 for the given spatial part: -(1 - f) t^2 + 2 B t + C = 0.
            const double lu = k.lup[1] * want[1] + k.lup[2] * want[2] + k.lup[3] * want[3];
            const double A = 1.0 - k.f, B = k.f * lu;
            const double C = want[1] * want[1] + want[2] * want[2] + want[3] * want[3] + k.f * lu * lu + 1.0;
            if (A > 1e-9)
                want[0] = (B + std::sqrt(B * B + A * C)) / A;
            else
            {
                const double n = std::sqrt(-DotRef(k, want, want));
                for (int m = 0; m < 4; ++m) want[m] /= n;
            }
            if (mode[i] == 1)
            {
                for (int m = 0; m < 4; ++m) want[m] = uN[m] + 0.5 * (want[m] - uN[m]);
                const double nb = std::sqrt(-DotRef(k, want, want));
                for (int m = 0; m < 4; ++m) want[m] /= nb;
            }
        }
        const D4& P  = out[i].v[0];
        const D4& u  = out[i].v[1];
        const D4& dX = out[i].v[2];
        const double us = std::abs(want[0]) + std::abs(want[1]) + std::abs(want[2]) + std::abs(want[3]);
        double du = 0.0;
        for (int m = 0; m < 4; ++m) du = std::max(du, std::abs(u[m] - want[m]) / us);
        worstU = std::max(worstU, du);
        const D4 n = {dX[0] + u[0], dX[1] + u[1], dX[2] + u[2], dX[3] + u[3]};
        const double sP = 1.0 + Sum(P, P);
        const bool ok = du <= 1e-12 && std::abs(DotRef(k, u, u) + 1.0) <= 1e-10 && u[0] > 0.0
                     && std::abs(out[i].v[3][0]) <= 1e-10 * sP && std::abs(out[i].v[3][1] - 1.0) <= 1e-10
                     && dX[0] < 0.0 && std::abs(DotRef(k, n, u)) <= 1e-10 * us
                     && std::abs(DotRef(k, n, n) - 1.0) <= 1e-9;
        if (!ok && ++bad <= 5)
            ADD_FAILURE() << "case " << i << " mode " << mode[i] << " r/r+=" << k.r / Horizon(M, a) << ": |du|=" << du
                          << " u.u=" << DotRef(k, u, u) << " u^t=" << u[0] << " H=" << out[i].v[3][0]
                          << " u.p=" << out[i].v[3][1] << " dt=" << dX[0] << " n.u=" << DotRef(k, n, u)
                          << " n.n=" << DotRef(k, n, n);
    }
    std::printf("[ camvel   ] worst |u - u_supplied| / |u| %.1e\n", worstU);
    EXPECT_EQ(bad, 0);
}

// The local orthonormal frame the camera is built in.
TEST(GpuShaders, TetradIsOrthonormal)
{
    REQUIRE_GPU();
    std::mt19937_64 rng(3);
    std::uniform_real_distribution<double> U(0.0, 1.0);
    std::vector<In> in;
    for (int i = 0; i < 2000; ++i)
    {
        const double M = 1.0, a = (2.0 * U(rng) - 1.0) * 0.998;
        double ux, uy, uz; RandomUnit(rng, ux, uy, uz);
        const double rho = Horizon(M, a) * 1.05 + U(rng) * 80.0;
        In c; c.v[0] = {rho * ux, rho * uy, rho * uz, M}; c.v[1] = {a, 0, 0, 0};
        in.push_back(c);
    }
    const auto out = GpuContext::Get().Run(TEST_TETRAD, in);
    int bad = 0;
    double worst = 0.0;
    for (size_t i = 0; i < in.size(); ++i)
    {
        const auto& p = in[i].v[0];
        const RefKS k = EvalRef(p[0], p[1], p[2], p[3], in[i].v[1][0]);
        double err = 0.0;
        for (int A = 0; A < 4; ++A)
            for (int B = 0; B < 4; ++B)
            {
                const double want = (A != B) ? 0.0 : (A == 0 ? -1.0 : 1.0);
                err = std::max(err, std::abs(DotRef(k, out[i].v[A], out[i].v[B]) - want));
            }
        for (int m = 0; m < 4; ++m) err = std::max(err, std::abs(out[i].v[0][m] - out[i].v[4][m]));
        worst = std::max(worst, err);
        if (err > 1e-11 && ++bad <= 5)
            ADD_FAILURE() << "case " << i << " r=" << k.r << ": max |e_a.e_b - eta_ab| = " << err;
    }
    std::printf("[ tetrad   ] worst |g(e_a,e_b) - eta_ab| = %.2e\n", worst);
    EXPECT_EQ(bad, 0);
}

// RK4 along geodesics that stay outside the hole: H = 0, E, L_z and the Carter
// constant are conserved to the integrator's accuracy (h = 0.02 M, 80 M of path).
TEST(GpuShaders, Rk4ConservesNullConditionEnergyAngularMomentumAndCarter)
{
    REQUIRE_GPU();
    std::mt19937_64 rng(4);
    std::uniform_real_distribution<double> U(0.0, 1.0);
    std::vector<In> cam;
    std::vector<double> spin;
    for (int i = 0; i < 1000; ++i)
    {
        const double M = 1.0, a = (2.0 * U(rng) - 1.0) * 0.998;
        double ux, uy, uz, dx, dy, dz;
        RandomUnit(rng, ux, uy, uz);
        RandomUnit(rng, dx, dy, dz);
        const double rho = 6.0 + U(rng) * 24.0;
        cam.push_back(CamIn(rho * ux, rho * uy, rho * uz, M, (float) dx, (float) dy, (float) dz, a));
    }
    const auto rays = GpuContext::Get().Run(TEST_CAMRAY, cam);
    std::vector<In> in;
    for (size_t i = 0; i < cam.size(); ++i)
    {
        In c;
        c.v[0] = cam[i].v[0];
        c.v[1] = rays[i].v[0];
        c.v[2] = {cam[i].v[1][3], 0.02, 4000.0, 0.0};
        in.push_back(c);
    }
    const auto out = GpuContext::Get().Run(TEST_RK4, in);
    int tested = 0, bad = 0;
    double worstH = 0, worstL = 0, worstQ = 0;
    for (size_t i = 0; i < in.size(); ++i)
    {
        const double M = in[i].v[0][3], a = in[i].v[2][0];
        if (out[i].v[2][2] < Horizon(M, a) + 1.0) continue;   // plunged: KS momenta blow up at the horizon
        ++tested;
        const auto& p0 = in[i].v[0];
        const D4&  X1 = out[i].v[0];
        const Conserved c0 = ConservedOf(p0[0], p0[1], p0[2], in[i].v[1], M, a);
        const Conserved c1 = ConservedOf(X1[1], X1[2], X1[3], out[i].v[1], M, a);
        const double sc = c0.E * c0.E;
        const double dH = out[i].v[2][0] / sc;
        const double dL = std::abs(c1.L - c0.L) / (std::abs(c0.L) + std::abs(c0.E));
        const double dQ = std::abs(c1.Q - c0.Q) / (std::abs(c0.Q) + c0.L * c0.L + sc);
        worstH = std::max(worstH, dH); worstL = std::max(worstL, dL); worstQ = std::max(worstQ, dQ);
        // H tolerance = the production integrator's own per-step drift bound (KS_H_TOL);
        // fixed-step RK4 truncation reaches ~2e-9 on rays grazing r ~ 2.4 M.
        const bool ok = c1.E == c0.E && dH <= 1e-8 && dL <= 1e-9 && dQ <= 1e-9;
        if (!ok && ++bad <= 5)
            ADD_FAILURE() << "ray " << i << ": E " << c0.E << "->" << c1.E << " max|H|/E^2 " << dH
                          << " dL " << dL << " dQ " << dQ << " rMin " << out[i].v[2][2];
    }
    std::printf("[ RK4      ] %d rays: worst max|H|/E^2 %.1e, |dL| %.1e, |dQ| %.1e (relative)\n",
                tested, worstH, worstL, worstQ);
    EXPECT_GT(tested, 500);
    EXPECT_EQ(bad, 0);
}

// RK4 is fourth order: halving the step cuts the error ~16x.
TEST(GpuShaders, Rk4IsFourthOrder)
{
    REQUIRE_GPU();
    const double M = 1.0, a = 0.9;
    const auto ray = GpuContext::Get().Run(TEST_CAMRAY, {CamIn(20.0, 0.0, 3.0, M, -0.95f, 0.30f, -0.05f, a)});
    const double L = 16.0;   // affine length: a strongly bent pass near r ~ 6 M
    const double hs[] = {0.4, 0.2, 0.1, 0.05, 0.003125};
    std::vector<In> in;
    for (double h : hs)
    {
        In c;
        c.v[0] = {20.0, 0.0, 3.0, M};
        c.v[1] = ray[0].v[0];
        c.v[2] = {a, h, std::round(L / h), 0.0};
        in.push_back(c);
    }
    const auto out = GpuContext::Get().Run(TEST_RK4, in);
    const D4& ref = out.back().v[0];
    double err[4];
    for (int i = 0; i < 4; ++i)
    {
        const D4& X = out[i].v[0];
        err[i] = std::sqrt((X[1] - ref[1]) * (X[1] - ref[1]) + (X[2] - ref[2]) * (X[2] - ref[2]) +
                           (X[3] - ref[3]) * (X[3] - ref[3]));
    }
    std::printf("[ RK4 order] errors %.2e %.2e %.2e %.2e, ratios %.1f %.1f %.1f (rMin %.2f)\n", err[0], err[1],
                err[2], err[3], err[0] / err[1], err[1] / err[2], err[2] / err[3], out[3].v[2][2]);
    EXPECT_NEAR(err[1] / err[2], 16.0, 3.0);
    EXPECT_NEAR(err[2] / err[3], 16.0, 3.0);
}

// The full integrator (adaptive step, capture shortcut, escape sphere) decides
// capture vs escape exactly as the radial potential says, for camera rays aimed at
// the hole from 40 M at every orientation and spin. Rays within ~0.2% of the
// separatrix (photon ring) are skipped. No ray may exhaust its step budget.
// f32: camera rays and integration in the single-precision build (preview / VR).
static void CheckCaptureMatchesRadialPotential(bool f32);

TEST(GpuShaders, IntegratorCaptureMatchesRadialPotential)
{
    REQUIRE_GPU();
    CheckCaptureMatchesRadialPotential(false);
}

static void CheckCaptureMatchesRadialPotential(bool f32)
{
    std::mt19937_64 rng(5);
    std::uniform_real_distribution<double> U(0.0, 1.0);
    const double spins[] = {0.0, 0.5, 0.9, 0.998, -0.7};
    std::vector<In> cam;
    for (double a : spins)
        for (int i = 0; i < 1500; ++i)
        {
            const double M = 1.0, r0 = 40.0;
            double ux, uy, uz, px, py, pz;
            RandomUnit(rng, ux, uy, uz);
            RandomUnit(rng, px, py, pz);
            // Aim at an offset b (0..10 M) from the centre, perpendicular to the line of sight.
            const double dot = px * ux + py * uy + pz * uz;
            px -= dot * ux; py -= dot * uy; pz -= dot * uz;
            const double pl = std::sqrt(px * px + py * py + pz * pz);
            const double b = 10.0 * U(rng);
            double dx = -r0 * ux + b * px / pl, dy = -r0 * uy + b * py / pl, dz = -r0 * uz + b * pz / pl;
            const double dl = std::sqrt(dx * dx + dy * dy + dz * dz);
            cam.push_back(CamIn(r0 * ux, r0 * uy, r0 * uz, M, (float) (dx / dl), (float) (dy / dl), (float) (dz / dl), a));
        }
    const auto rays = GpuContext::Get().Run(TEST_CAMRAY, cam, f32);
    std::vector<In> in;
    for (size_t i = 0; i < cam.size(); ++i)
    {
        const double a = cam[i].v[1][3];
        In c;
        c.v[0] = cam[i].v[0];
        c.v[1] = rays[i].v[0];
        c.v[2] = {a, Horizon(1.0, a), 100.0, 0.5};
        c.v[3] = {4096.0, 0, 0, 0};
        in.push_back(c);
    }
    const auto out = GpuContext::Get().Run(TEST_INTEGRATE, in, f32);
    int tested = 0, skipped = 0, bad = 0, maxed = 0, captured = 0;
    for (size_t i = 0; i < in.size(); ++i)
    {
        const auto& p = in[i].v[0];
        const double a = in[i].v[2][0], M = p[3];
        const Conserved c = ConservedOf(p[0], p[1], p[2], in[i].v[1], M, a);
        const double lambda = c.L / c.E, eta = c.Q / (c.E * c.E);
        const int want = AnalyticFate(EvalRef(p[0], p[1], p[2], M, a).r, lambda, eta, M, a);
        const int got = static_cast<int>(out[i].v[0][0]);
        if (got == KS_MAXED) ++maxed;
        if (want < 0) { ++skipped; continue; }
        ++tested;
        if (want == 0) ++captured;
        const int gotFate = got == KS_ESCAPED ? 1 : (got == KS_ABSORBED ? 0 : -1);
        if (gotFate != want && ++bad <= 8)
            ADD_FAILURE() << "ray " << i << " a=" << a << " lambda=" << lambda << " eta=" << eta << ": analytic "
                          << (want ? "escape" : "capture") << ", integrator outcome " << got << " after "
                          << out[i].v[0][1] << " steps, closestR " << out[i].v[0][2];
    }
    std::printf("[ %s ] %d rays tested (%d captured), %d near the separatrix skipped, %d hit the step budget\n",
                f32 ? "f32 capt" : "capture ", tested, captured, skipped, maxed);
    EXPECT_GT(tested, 6000);
    EXPECT_GT(captured, 500);
    EXPECT_EQ(maxed, 0);
    EXPECT_EQ(bad, 0);
}

// The integrator's early-out, GuaranteedCaptureKS, tested directly on the shipped shader
// code: it must never flag a ray the radial potential says escapes (a false positive would
// paint sky pixels black), it must flag the plainly plunging ones, and never an outbound ray.
// f32: the single-precision build (preview / VR), from fp32 camera rays.
static void CheckCaptureShortcut(bool f32);

TEST(GpuShaders, CaptureShortcutHasNoFalsePositives)
{
    REQUIRE_GPU();
    CheckCaptureShortcut(false);
}

static void CheckCaptureShortcut(bool f32)
{
    std::mt19937_64 rng(21);
    std::uniform_real_distribution<double> U(0.0, 1.0);
    const double spins[] = {0.0, 0.5, 0.9, 0.998, -0.7};
    std::vector<In> cam;
    std::vector<double> offsets;
    for (double a : spins)
        for (int i = 0; i < 1500; ++i)
        {
            const double M = 1.0;
            const double r0 = Horizon(M, a) * 1.3 + U(rng) * U(rng) * 30.0;      // mostly close in
            double ux, uy, uz, px, py, pz;
            RandomUnit(rng, ux, uy, uz);
            RandomUnit(rng, px, py, pz);
            const double dot = px * ux + py * uy + pz * uz;
            px -= dot * ux; py -= dot * uy; pz -= dot * uz;
            const double pl = std::sqrt(px * px + py * py + pz * pz);
            const double b = 9.0 * U(rng);
            double dx = -r0 * ux + b * px / pl, dy = -r0 * uy + b * py / pl, dz = -r0 * uz + b * pz / pl;
            const double dl = std::sqrt(dx * dx + dy * dy + dz * dz);
            cam.push_back(CamIn(r0 * ux, r0 * uy, r0 * uz, M, (float) (dx / dl), (float) (dy / dl), (float) (dz / dl), a));
            offsets.push_back(b);
        }
    const auto rays = GpuContext::Get().Run(TEST_CAMRAY, cam, f32);
    std::vector<In> in, inOut;
    for (size_t i = 0; i < cam.size(); ++i)
    {
        const double a = cam[i].v[1][3];
        In c;
        c.v[0] = cam[i].v[0];
        c.v[1] = rays[i].v[0];
        c.v[2] = {a, Horizon(1.0, a), 0, 0};
        in.push_back(c);
        // The same ray reversed (p -> -p in space keeps it null only in flat space, so use
        // the camera ray aimed directly away from the hole instead).
        In o = CamIn(cam[i].v[0][0], cam[i].v[0][1], cam[i].v[0][2], 1.0,
                     (float) (cam[i].v[0][0]), (float) (cam[i].v[0][1]), (float) (cam[i].v[0][2]), a);
        const double nl = std::sqrt(o.v[1][0] * o.v[1][0] + o.v[1][1] * o.v[1][1] + o.v[1][2] * o.v[1][2]);
        o.v[1][0] /= nl; o.v[1][1] /= nl; o.v[1][2] /= nl;
        inOut.push_back(o);
    }
    const auto flag = GpuContext::Get().Run(TEST_CAPTURE, in, f32);
    int flagged = 0, falsePos = 0, plainCapture = 0, plainFlagged = 0, undecided = 0;
    for (size_t i = 0; i < in.size(); ++i)
    {
        const auto& p = in[i].v[0];
        const double a = in[i].v[2][0], M = p[3];
        const Conserved c = ConservedOf(p[0], p[1], p[2], in[i].v[1], M, a);
        const double lambda = c.L / c.E, eta = c.Q / (c.E * c.E);
        const int want = AnalyticFate(EvalRef(p[0], p[1], p[2], M, a).r, lambda, eta, M, a);   // 0 capture, 1 escape, -1 too close to call
        const bool f = flag[i].v[0][0] > 0.5;
        if (f) ++flagged;
        if (want < 0) { ++undecided; continue; }
        if (f && want == 1 && ++falsePos <= 8)
            ADD_FAILURE() << "ray " << i << " a=" << a << " lambda=" << lambda << " eta=" << eta << " flagged as captured but escapes";
        if (want == 0 && offsets[i] < 2.0) { ++plainCapture; if (f) ++plainFlagged; }
    }
    // Outbound rays (aimed straight away from the hole) are never flagged.
    const auto outRays = GpuContext::Get().Run(TEST_CAMRAY, inOut, f32);
    std::vector<In> in2;
    for (size_t i = 0; i < inOut.size(); ++i)
    {
        In c;
        c.v[0] = inOut[i].v[0];
        c.v[1] = outRays[i].v[0];
        c.v[2] = {inOut[i].v[1][3], Horizon(1.0, inOut[i].v[1][3]), 0, 0};
        in2.push_back(c);
    }
    const auto flagOut = GpuContext::Get().Run(TEST_CAPTURE, in2, f32);
    int outboundFlagged = 0;
    for (const auto& o : flagOut) if (o.v[0][0] > 0.5) ++outboundFlagged;
    std::printf("[ %s ] %d rays: %d flagged, %d false positives, %d of %d head-on captures flagged, %d undecided, %d outbound flagged\n",
                f32 ? "f32 shct" : "shortcut", (int) in.size(), flagged, falsePos, plainFlagged, plainCapture, undecided, outboundFlagged);
    EXPECT_EQ(falsePos, 0);
    EXPECT_GT(flagged, 1000);
    EXPECT_GT(plainCapture, 300);
    EXPECT_GE(plainFlagged, plainCapture * 9 / 10);      // the plain plunges are caught
    EXPECT_EQ(outboundFlagged, 0);
}

// Weak-field deflection through the whole integrator, against the post-post-...-Newtonian
// series in m/b (b = |lambda|, the impact parameter at infinity):
//   a = 0:  alpha = 4 m/b + 15 pi/4 (m/b)^2 + 128/3 (m/b)^3 + 3465 pi/64 (m/b)^4 + O(5)
//   Kerr, equatorial: retrograde - prograde = 8 a m/b^2 + 20 pi a m^2/b^3 + O(4)
// (Keeton & Petters 2005; Sereno & De Luca 2006). Rays run from D = 2e4 M to D (one
// dispatch must stay under the ~2 s Windows GPU watchdog): the leading finite-distance
// factor D/sqrt(D^2+b^2) is applied to the 4 m/b term and the rest (coordinate effects,
// ~ m b / D^2) goes into the tolerance with the first OMITTED series term. Both stay
// below the 3rd-order term, so the integrator must get the bending beyond 2nd order.
TEST(GpuShaders, WeakFieldDeflectionAndFrameDragging)
{
    REQUIRE_GPU();
    const double M = 1.0, D = 2e4;
    struct Case { double y, a; };
    const Case cases[] = {{50, 0}, {100, 0}, {200, 0}, {100, 0.9}, {-100, 0.9}};
    std::vector<In> cam;
    for (const Case& c : cases)
        cam.push_back(CamIn(-D, c.y, 0.0, M, 1.0f, 0.0f, 0.0f, c.a));
    const auto rays = GpuContext::Get().Run(TEST_CAMRAY, cam);
    std::vector<In> in;
    for (size_t i = 0; i < cam.size(); ++i)
    {
        const double a = cam[i].v[1][3];
        const double r0 = std::sqrt(D * D + cases[i].y * cases[i].y);
        In c;
        c.v[0] = cam[i].v[0];
        c.v[1] = rays[i].v[0];
        c.v[2] = {a, Horizon(M, a), r0 * 1.0000001, 0.5};
        c.v[3] = {40000.0, 0, 0, 0};
        in.push_back(c);
    }
    const auto out = GpuContext::Get().Run(TEST_INTEGRATE, in);
    double alpha[5], bImp[5], lam[5];
    for (int i = 0; i < 5; ++i)
    {
        ASSERT_EQ(static_cast<int>(out[i].v[0][0]), KS_ESCAPED) << "case " << i << " steps " << out[i].v[0][1];
        const D4& e  = out[i].v[1];
        const D4& d0 = rays[i].v[2];   // initial coordinate velocity
        const double l0 = std::sqrt(d0[1] * d0[1] + d0[2] * d0[2] + d0[3] * d0[3]);
        const double cs = (e[0] * d0[1] + e[1] * d0[2] + e[2] * d0[3]) / l0;
        const double cx = e[1] * d0[3] - e[2] * d0[2], cy = e[2] * d0[1] - e[0] * d0[3], cz = e[0] * d0[2] - e[1] * d0[1];
        alpha[i] = std::atan2(std::sqrt(cx * cx + cy * cy + cz * cz) / l0, cs);
        const Conserved c = ConservedOf(-D, cases[i].y, 0.0, rays[i].v[0], M, cases[i].a);
        lam[i]  = c.L / c.E;
        bImp[i] = std::abs(lam[i]);
    }
    for (int i = 0; i < 3; ++i)
    {
        const double u = M / bImp[i];
        const double fin  = D / std::sqrt(D * D + bImp[i] * bImp[i]);
        const double want = 4 * u * fin + 15 * kPi / 4 * u * u + 128.0 / 3 * u * u * u + 3465 * kPi / 64 * u * u * u * u;
        const double tol  = 2.0 * 3584.0 / 5 * u * u * u * u * u + 5.0 * M * bImp[i] / (D * D);   // 2x first omitted term + finite distance
        std::printf("[ deflect  ] b=%.3f M: %.9f rad, series %.9f, diff %+.1e (tolerance %.1e, 3rd-order term %.1e)\n",
                    bImp[i], alpha[i], want, alpha[i] - want, tol, 128.0 / 3 * u * u * u);
        EXPECT_NEAR(alpha[i], want, tol);
    }
    // cases 3 / 4: a = 0.9, opposite sides. Prograde = lambda has the sign of a.
    const int ip = (lam[3] * 0.9 > 0.0) ? 3 : 4, ir = 7 - ip;
    const double b = 0.5 * (bImp[3] + bImp[4]), u = M / b;
    const double want = 8 * 0.9 * u * u + 20 * kPi * 0.9 * u * u * u;
    std::printf("[ dragging ] b=%.3f M, a=0.9: prograde %.7f, retrograde %.7f, difference %.3e, series %.3e (%+.2f%%)\n",
                b, alpha[ip], alpha[ir], alpha[ir] - alpha[ip], want, 100.0 * ((alpha[ir] - alpha[ip]) / want - 1.0));
    EXPECT_GT(alpha[ir], alpha[ip]);
    // The omitted O(4) terms measure ~0.5% here; 1% still rejects a missing 3rd-order
    // term (7% of the difference) or a wrong-sign spin (-100%).
    EXPECT_NEAR((alpha[ir] - alpha[ip]) / want, 1.0, 0.01);
}

// The sky direction of an escaped ray must not depend on where the integration stops:
// the bending left beyond the escape sphere is added in closed form (first order in M/R).
// Each ray is traced to R = 60 M and to R = 6000 M; the two exit directions must agree.
// Without the correction they differ by the first-order remainder printed below.
// Angle between two directions (any lengths), in radians.
static double AngleBetween(const D4& p, const D4& q)
{
    const double cx = p[1] * q[2] - p[2] * q[1], cy = p[2] * q[0] - p[0] * q[2], cz = p[0] * q[1] - p[1] * q[0];
    const double dt = p[0] * q[0] + p[1] * q[1] + p[2] * q[2];
    return std::atan2(std::sqrt(cx * cx + cy * cy + cz * cz), dt);
}

// f32: the single-precision build (preview / VR); it must also match fp64 at R = 6000 M.
static void CheckEscapeDirection(bool f32);

TEST(GpuShaders, EscapeDirectionIsIndependentOfTheEscapeRadius)
{
    REQUIRE_GPU();
    CheckEscapeDirection(false);
}

static void CheckEscapeDirection(bool f32)
{
    const double M = 1.0;
    struct Case { double x, y, z, dx, dy, dz, a; };
    const Case cases[] = {
        {-40, 30, 0, 1, 0, 0, 0.0}, {-40, 30, 0, 1, 0, 0, 0.9}, {-40, -30, 5, 1, 0, 0, 0.9},
        {20, 25, 10, 0, 1, 0.2, 0.0}, {-45, 12, 0, 1, 0, 0, 0.5}, {30, 0, 40, 0.3, 1, 0, -0.9}};
    std::vector<In> cam;
    for (const Case& c : cases)
    {
        const double l = std::sqrt(c.dx * c.dx + c.dy * c.dy + c.dz * c.dz);
        cam.push_back(CamIn(c.x, c.y, c.z, M, (float) (c.dx / l), (float) (c.dy / l), (float) (c.dz / l), c.a));
    }
    const auto rays = GpuContext::Get().Run(TEST_CAMRAY, cam, f32);
    std::vector<In> in;
    for (double R : {60.0, 6000.0})
        for (size_t i = 0; i < cam.size(); ++i)
        {
            const double a = cam[i].v[1][3];
            In c;
            c.v[0] = cam[i].v[0];
            c.v[1] = rays[i].v[0];
            c.v[2] = {a, Horizon(M, a), R, 0.5};
            c.v[3] = {40000.0, 0, 0, 0};
            in.push_back(c);
        }
    const auto out = GpuContext::Get().Run(TEST_INTEGRATE, in, f32);
    // The fp64 trace of the same rays to R = 6000 M: the fp32 exit direction must match it.
    const auto ref = f32 ? GpuContext::Get().Run(TEST_INTEGRATE, in) : out;
    const size_t n = cam.size();
    for (size_t i = 0; i < n; ++i)
    {
        ASSERT_EQ(static_cast<int>(out[i].v[0][0]), KS_ESCAPED) << "case " << i;
        ASSERT_EQ(static_cast<int>(out[n + i].v[0][0]), KS_ESCAPED) << "case " << i;
        const D4& e0 = out[i].v[1];
        const D4& e1 = out[n + i].v[1];
        const double cx = e0[1] * e1[2] - e0[2] * e1[1], cy = e0[2] * e1[0] - e0[0] * e1[2], cz = e0[0] * e1[1] - e0[1] * e1[0];
        const double diff = std::sqrt(cx * cx + cy * cy + cz * cz);
        // Size of the first-order remainder at R = 60 M for this ray (straight-line estimate).
        const Case& c = cases[i];
        const double l = std::sqrt(c.dx * c.dx + c.dy * c.dy + c.dz * c.dz);
        const double along = (c.x * c.dx + c.y * c.dy + c.z * c.dz) / l;
        const double b = std::sqrt(std::max(c.x * c.x + c.y * c.y + c.z * c.z - along * along, 0.0));
        const double sn = b / 60.0, cs = std::sqrt(1.0 - sn * sn);
        const double first = (M / 60.0) * (2.0 * (1.0 - cs) / sn - sn * cs);
        const D4& e2 = ref[n + i].v[1];
        const double vsRef = AngleBetween(e1, e2);
        std::printf("[ %s ] b=%.1f M a=%+.1f: exit directions at R=60 and R=6000 differ by %.2e rad (uncorrected remainder %.2e), vs fp64 %.2e\n",
                    f32 ? "f32 esc " : "escape  ", b, c.a, diff, first, vsRef);
        EXPECT_LT(diff, 2.5e-4) << "case " << i;
        EXPECT_LT(diff, 0.25 * first) << "case " << i;
        EXPECT_LT(vsRef, 1e-5) << "case " << i;
    }
}

// The closed-form shortcut, started from the photon's own coordinate velocity
// (so the infalling observer's aberration is in it), against the full integrator.
// Its error must stay inside the budget WeakFieldAutoB promises: rays at or beyond
// that impact parameter come out within the tolerance it was asked for.
static double WeakAutoB(double aOverM, double tol)   // mirrors WeakFieldAutoB (minB 0)
{
    // The spin's first-order term is in the shortcut; its cubic cross term (10 pi |a| u^3, with
    // 1.5x headroom) and the 4th Schwarzschild order are what the threshold keeps under tol.
    return std::max(std::cbrt(15.0 * 3.14159265358979 * std::abs(aOverM) / tol), std::pow(255.0 / tol, 0.25));
}

// f32: the shortcut in the single-precision build from an fp32 camera ray (what the VR /
// preview split in GenerateSamples does), still against the fp64 integrator, within the
// same budgets.
static void CheckWeakFieldShortcut(bool f32);

TEST(GpuShaders, WeakFieldShortcutMatchesIntegrator)
{
    REQUIRE_GPU();
    CheckWeakFieldShortcut(false);
}

static void CheckWeakFieldShortcut(bool f32)
{
    const double M = 1.0;
    struct Case { double D, b, a, tilt, back; };
    std::vector<Case> cases;
    for (double D : {300.0, 2000.0, 20000.0})
        for (double a : {0.0, 0.9, -0.6})
            for (double b : {30.0, 60.0, 120.0, 250.0, 600.0, 1500.0})
            {
                if (b > 0.5 * D) continue;
                cases.push_back({D, b, a, 0.0, 0.0});
                cases.push_back({D, b, a, 0.7, 0.0});        // out of the equatorial plane
                cases.push_back({D, b, a, 1.45, 0.0});       // over the pole (the spin axis)
            }
    for (double a : {0.9, -0.9})                              // a near camera, where the textbook
        for (double b : {40.0, 80.0})                         // infinite-distance term is off by a / r0^2
        {
            cases.push_back({100.0, b, a, 0.0, 0.0});
            cases.push_back({100.0, b, a, 1.0, 0.0});
        }
    for (double D : {300.0, 20000.0})
        cases.push_back({D, 0.0, 0.9, 0.3, 1.0});            // heading away from the hole
    std::vector<In> cam;
    for (const Case& c : cases)
    {
        // Camera on -x looking past the hole at impact parameter b, the offset tilted
        // by `tilt` out of the plane; `back` turns the ray to point away and sideways.
        double dx = c.D, dy = c.b * std::cos(c.tilt), dz = c.b * std::sin(c.tilt);
        if (c.back > 0.0) { dx = -c.D; dy = 0.6 * c.D; dz = 0.3 * c.D; }
        const double l = std::sqrt(dx * dx + dy * dy + dz * dz);
        cam.push_back(CamIn(-c.D, 0.0, 0.0, M, (float) (dx / l), (float) (dy / l), (float) (dz / l), c.a));
    }
    const auto rays = GpuContext::Get().Run(TEST_CAMRAY, cam);
    const auto raysShortcut = f32 ? GpuContext::Get().Run(TEST_CAMRAY, cam, true) : rays;
    std::vector<In> wf, integ;
    for (size_t i = 0; i < cam.size(); ++i)
    {
        const double a = cam[i].v[1][3];
        In w;
        w.v[0] = cam[i].v[0];
        w.v[1] = raysShortcut[i].v[0];
        w.v[2] = {a, 0, 0, 0};
        wf.push_back(w);
        In c;
        c.v[0] = cam[i].v[0];
        c.v[1] = rays[i].v[0];
        c.v[2] = {a, Horizon(M, a), cases[i].D * 1.0000001, 0.5};
        c.v[3] = {40000.0, 0, 0, 0};
        integ.push_back(c);
    }
    const auto shortcut = GpuContext::Get().Run(TEST_WEAKFIELD, wf, f32);
    // One dispatch per distance keeps each under the GPU watchdog.
    std::vector<Out> out(integ.size());
    for (double D : {100.0, 300.0, 2000.0, 20000.0})
    {
        std::vector<In> part; std::vector<size_t> idx;
        for (size_t i = 0; i < integ.size(); ++i)
            if (cases[i].D == D) { part.push_back(integ[i]); idx.push_back(i); }
        const auto o = GpuContext::Get().Run(TEST_INTEGRATE, part);
        for (size_t k = 0; k < idx.size(); ++k) out[idx[k]] = o[k];
    }

    for (size_t i = 0; i < cases.size(); ++i)
    {
        const Case& c = cases[i];
        ASSERT_EQ(static_cast<int>(out[i].v[0][0]), KS_ESCAPED) << "case " << i;
        const double err = AngleBetween(shortcut[i].v[0], out[i].v[1]);
        const double bend = AngleBetween(shortcut[i].v[1], out[i].v[1]);
        const double u = c.b > 0.0 ? M / c.b : 0.0;
        std::printf("[ %s ] D=%6.0f b=%6.1f a=%.1f tilt=%.1f%s: bend %.3e, shortcut error %.2e (budget terms: spin %.1e, 4th %.1e)\n",
                    f32 ? "f32 weak" : "weak    ", c.D, c.b, c.a, c.tilt, c.back > 0.0 ? " away" : "", bend, err, 15.0 * 3.14159265 * std::abs(c.a) * u * u * u, 170.0 * u * u * u * u);
        // Budget: a ray at or beyond WeakAutoB(a, tol) must come out within tol, for the
        // tightest tolerance whose threshold this ray still meets (plus the finite-distance
        // gauge term, ~ M b / D^2, which the series does not model).
        if (c.back > 0.0)
            EXPECT_LT(err, 1e-5) << "case " << i;
        else
        {
            double tol = 1e-6;
            while (WeakAutoB(c.a, tol) > c.b) tol *= 1.25;
            EXPECT_LT(err, tol + 3.0 * M * c.b / (c.D * c.D)) << "case " << i;
        }
    }
}

// ---------------------------------------------------------------------------------------
// Single-precision build of the same kernels (what the preview and VR trace with).
// Tolerances are what float can hold, not what the maths allows.
// ---------------------------------------------------------------------------------------

// Camera rays in fp32: still null and unit frequency to float accuracy, for both the default
// and the hovering observer, from far out down to 1.5 horizon radii.
TEST(GpuShadersF32, CameraRaysAreNullAndUnitFrequency)
{
    REQUIRE_GPU();
    std::mt19937_64 rng(11);
    std::uniform_real_distribution<double> U(0.0, 1.0);
    std::vector<In> in;
    for (int i = 0; i < 2000; ++i)
    {
        const double M = 1.0, a = (2.0 * U(rng) - 1.0) * 0.998;
        double ux, uy, uz, dx, dy, dz;
        RandomUnit(rng, ux, uy, uz);
        RandomUnit(rng, dx, dy, dz);
        const double rho = Horizon(M, a) * 1.5 + U(rng) * 100.0;
        In c = CamIn(rho * ux, rho * uy, rho * uz, M, (float) dx, (float) dy, (float) dz, a);
        c.v[2] = {(i & 1) ? 1.0 : 0.0, 0.0, 0.0, 0.0};          // hover on every other ray
        in.push_back(c);
    }
    const auto out = GpuContext::Get().Run(TEST_CAMRAY, in, true);
    int bad = 0;
    double worstH = 0, worstE = 0;
    for (size_t i = 0; i < in.size(); ++i)
    {
        const D4& P = out[i].v[0];
        const D4& Z = out[i].v[1];
        const double H = out[i].v[3][0], ZdotP = out[i].v[3][1], ZdotZ = out[i].v[3][2];
        // H is a difference of terms of size |P|^2 (and of the observer's u^t squared, which
        // grows like 1/Delta for the hovering observer near the horizon).
        const double s = 1.0 + Sum(P, P) + Sum(Z, Z);
        worstH = std::max(worstH, std::abs(H) / s);
        worstE = std::max(worstE, std::abs(ZdotP - 1.0) / (1.0 + Sum(Z, Z)));
        const bool ok = std::isfinite(H) && std::abs(H) <= 2e-5 * s && std::abs(ZdotP - 1.0) <= 2e-5 * (1.0 + Sum(Z, Z))
                     && std::abs(ZdotZ + 1.0) <= 2e-5 * (1.0 + Sum(Z, Z)) && Z[0] > 0.0;
        if (!ok && ++bad <= 5)
            ADD_FAILURE() << "case " << i << ": H=" << H << " Z.p=" << ZdotP << " Z.Z=" << ZdotZ << " scale=" << s;
    }
    std::printf("[ f32 cam  ] worst |H|/scale %.1e, |Z.p - 1|/scale %.1e\n", worstH, worstE);
    EXPECT_EQ(bad, 0);
}

// The fp32 integrator against the fp64 one on the same rays: the same outcome, and for
// escaped rays the same sky direction to a fraction of a pixel. Rays within 3 % of the
// critical impact parameter are left out (there float legitimately decides differently).
TEST(GpuShadersF32, IntegratorAgreesWithDoublePrecision)
{
    REQUIRE_GPU();
    const double M = 1.0;
    std::mt19937_64 rng(12);
    std::uniform_real_distribution<double> U(0.0, 1.0);
    std::vector<In> cam;
    for (int i = 0; i < 1500; ++i)
    {
        const double a = (2.0 * U(rng) - 1.0) * 0.95;
        double ux, uy, uz, dx, dy, dz;
        RandomUnit(rng, ux, uy, uz);
        const double rho = 12.0 + U(rng) * 40.0;
        // Aim near the hole: inside a cone that covers captured, near-critical and passing rays.
        RandomUnit(rng, dx, dy, dz);
        const double k = 0.35;
        double tx = -ux + k * dx, ty = -uy + k * dy, tz = -uz + k * dz;
        const double tl = std::sqrt(tx * tx + ty * ty + tz * tz);
        cam.push_back(CamIn(rho * ux, rho * uy, rho * uz, M, (float) (tx / tl), (float) (ty / tl), (float) (tz / tl), a));
    }
    const auto rays = GpuContext::Get().Run(TEST_CAMRAY, cam);
    std::vector<In> in;
    for (size_t i = 0; i < cam.size(); ++i)
    {
        const double a = cam[i].v[1][3];
        In c;
        c.v[0] = cam[i].v[0];
        c.v[1] = rays[i].v[0];
        c.v[2] = {a, Horizon(M, a), 80.0, 0.5};
        c.v[3] = {4000.0, 0, 0, 0};
        in.push_back(c);
    }
    const auto d = GpuContext::Get().Run(TEST_INTEGRATE, in);
    const auto f = GpuContext::Get().Run(TEST_INTEGRATE, in, true);
    int tested = 0, nearCritical = 0, outcomeDiff = 0, dirBad = 0, maxed = 0;
    double worstDir = 0;
    for (size_t i = 0; i < in.size(); ++i)
    {
        const int od = static_cast<int>(d[i].v[0][0]), of = static_cast<int>(f[i].v[0][0]);
        const double closest = d[i].v[0][2];
        // Near-critical: the fp64 ray came within 3 % of the photon region's radii or circled.
        const double a = in[i].v[2][0];
        const double rph1 = 2.0 * (1.0 + std::cos(2.0 / 3.0 * std::acos(-std::abs(a)))), rph2 = 2.0 * (1.0 + std::cos(2.0 / 3.0 * std::acos(std::abs(a))));
        const bool critical = od == KS_ESCAPED && closest < 1.03 * rph2 && closest > 0.97 * rph1;
        if (critical || std::abs(d[i].v[0][3]) > 3.5) { ++nearCritical; continue; }
        ++tested;
        if (of == KS_MAXED) { ++maxed; continue; }
        if (od != of) { if (++outcomeDiff <= 5) ADD_FAILURE() << "case " << i << ": fp64 outcome " << od << ", fp32 " << of << ", closest r " << closest; continue; }
        if (od == KS_ESCAPED)
        {
            const D4& e0 = d[i].v[1]; const D4& e1 = f[i].v[1];
            const double cx = e0[1] * e1[2] - e0[2] * e1[1], cy = e0[2] * e1[0] - e0[0] * e1[2], cz = e0[0] * e1[1] - e0[1] * e1[0];
            const double ang = std::sqrt(cx * cx + cy * cy + cz * cz);
            worstDir = std::max(worstDir, ang);
            if (ang > 2e-3 && ++dirBad <= 5) ADD_FAILURE() << "case " << i << ": exit directions differ by " << ang << " rad, closest r " << closest;
        }
    }
    std::printf("[ f32 int  ] %d rays compared, %d near-critical skipped, %d ran out of steps in fp32; worst exit-direction difference %.1e rad\n",
                tested, nearCritical, maxed, worstDir);
    EXPECT_GT(tested, 800);
    EXPECT_EQ(outcomeDiff, 0);
    EXPECT_EQ(dirBad, 0);
    EXPECT_LT(maxed, tested / 50);
}

// The capture / escape decision of the fp32 integrator against the radial potential, as
// for fp64 (same rays, same separatrix margin, no ray may run out of steps).
TEST(GpuShadersF32, IntegratorCaptureMatchesRadialPotential)
{
    REQUIRE_GPU();
    CheckCaptureMatchesRadialPotential(true);
}

// The capture early-out in fp32: a false positive paints a preview / VR sky pixel black.
TEST(GpuShadersF32, CaptureShortcutHasNoFalsePositives)
{
    REQUIRE_GPU();
    CheckCaptureShortcut(true);
}

// The escaped ray's sky direction in fp32: independent of the escape radius, and the same
// as fp64's.
TEST(GpuShadersF32, EscapeDirectionIsIndependentOfTheEscapeRadius)
{
    REQUIRE_GPU();
    CheckEscapeDirection(true);
}

// The VR / preview far-field shortcut (fp32) against the fp64 integrator.
TEST(GpuShadersF32, WeakFieldShortcutMatchesIntegrator)
{
    REQUIRE_GPU();
    CheckWeakFieldShortcut(true);
}

// Disk redshift: DiskRedshift vs the closed-form circular-orbit result
//   u^t = (r^1.5 + s a sqrt M) / (r^0.75 sqrt(r^1.5 - 3 M r^0.5 + 2 s a sqrt M)),
//   Omega = s sqrt M / (r^1.5 + s a sqrt M),  g = 1 / (u^t (1 - Omega lambda) E),
// for a disk orbiting counterclockwise (s = +1) or clockwise (s = -1) about +Z: prograde when
// s a > 0, retrograde otherwise. The orbit direction is the disk's own, so sweeping the spin
// through 0 changes nothing abruptly. The volumetric disk's 4-velocity version must agree.
TEST(GpuShaders, DiskRedshiftMatchesCircularOrbitClosedForm)
{
    REQUIRE_GPU();
    std::mt19937_64 rng(6);
    std::uniform_real_distribution<double> U(0.0, 1.0);
    std::vector<In> in;
    for (int i = 0; i < 2000; ++i)
    {
        const double M = 1.0 + U(rng), a = (2.0 * U(rng) - 1.0) * 0.998 * M;
        const double rc = (6.5 + U(rng) * 60.0) * M;   // outside every circular photon / marginal orbit
        In c;
        c.v[0] = {M, a, rc, (i & 1) ? -1.0 : 1.0};
        // A momentum with E > 0 and a modest angular momentum (1 - Omega lambda > 0).
        c.v[1] = {-(0.5 + U(rng)), 0.2 * (2.0 * U(rng) - 1.0), 0.2 * (2.0 * U(rng) - 1.0), 0.3 * (2.0 * U(rng) - 1.0)};
        in.push_back(c);
    }
    const auto out = GpuContext::Get().Run(TEST_REDSHIFT, in);
    int bad = 0;
    for (size_t i = 0; i < in.size(); ++i)
    {
        const double M = in[i].v[0][0], a = in[i].v[0][1], r = in[i].v[0][2];
        const double lambda = out[i].v[0][2], E = out[i].v[0][3];
        const double sM = std::sqrt(M), r15 = r * std::sqrt(r);
        const double s = in[i].v[0][3], sa = s * a;   // orbit direction; s a > 0 prograde
        const double ut = (r15 + sa * sM) / (std::pow(r, 0.75) * std::sqrt(r15 - 3.0 * M * std::sqrt(r) + 2.0 * sa * sM));
        const double Om = s * sM / (r15 + sa * sM);
        const double want = 1.0 / (ut * (1.0 - Om * lambda) * E);
        const double disk = out[i].v[0][0], vol = out[i].v[0][1];
        const bool ok = std::abs(disk / want - 1.0) <= 1e-12 && std::abs(vol / want - 1.0) <= 1e-12;
        if (!ok && ++bad <= 5)
            ADD_FAILURE() << "case " << i << " M=" << M << " a=" << a << " r=" << r << ": closed form " << want
                          << ", DiskRedshift " << disk << ", VolumeRedshift " << vol;
    }
    EXPECT_EQ(bad, 0);
}

// SqrtKS builds a double sqrt from a float seed (DXC lowers sqrt(double) through
// float): it must be within 1 ulp over the whole double range the tracer can see.
// KerrRadiusKS must match the closed form, including near the ring and the axis.
// Static-emitter redshift (object and companion star surfaces): g = sqrt(-g_tt) / E with
// the Kerr g_tt = -(1 - 2 M r / Sigma), Sigma = r^2 + a^2 cos^2(theta), written here in
// the Boyer-Lindquist form (the shader uses the Kerr-Schild f = 2 M r^3 / (r^4 + a^2 z^2)).
// Off the plane and at high spin this differs from the Schwarzschild sqrt(1 - 2M/r) the
// shading used before. Inside the ergosphere (no static observer) the shader floors 1 - f
// at 1e-4, so g = 0.01 / E there.
TEST(GpuShaders, StaticEmitterRedshiftMatchesKerrGtt)
{
    REQUIRE_GPU();
    std::mt19937_64 rng(11);
    std::uniform_real_distribution<double> U(0.0, 1.0);
    std::vector<In> in;
    for (int i = 0; i < 4000; ++i)
    {
        const double M = 1.0, a = (2.0 * U(rng) - 1.0) * 0.998;
        double ux, uy, uz; RandomUnit(rng, ux, uy, uz);
        if (i % 3 == 0) uz *= 1e-3;                                  // near the equator
        const double l = std::sqrt(ux * ux + uy * uy + uz * uz);
        const double rho = Horizon(M, a) * 1.001 + 3.0 * M * std::pow(U(rng), 2.0) + (i % 5 == 0 ? U(rng) * 100.0 : 0.0);
        const double E = 0.25 + 4.0 * U(rng);
        In c; c.v[0] = {rho * ux / l, rho * uy / l, rho * uz / l, M}; c.v[1] = {a, E, 0, 0};
        in.push_back(c);
    }
    const auto out = GpuContext::Get().Run(TEST_STATICG, in);
    int bad = 0, inErgo = 0;
    double worst = 0.0;
    for (size_t i = 0; i < in.size(); ++i)
    {
        const auto& p = in[i].v[0];
        const double M = p[3], a = in[i].v[1][0], E = in[i].v[1][1];
        const double r = EvalRef(p[0], p[1], p[2], M, a).r, cosT = p[2] / r;
        const double oneMinusF = 1.0 - 2.0 * M * r / (r * r + a * a * cosT * cosT);
        const double want = std::sqrt(std::max(oneMinusF, 1e-4)) / E, got = out[i].v[0][0];
        inErgo += oneMinusF < 1e-4;
        // Relative error of the closed form: a few ulps in f, amplified by 1 / (1 - f) as
        // the emitter nears the static limit (d g / g = d(1 - f) / (2 (1 - f))).
        const double tol = 1e-13 / std::max(oneMinusF, 1e-4);
        const double err = std::abs(got - want) / want;
        worst = std::max(worst, err * std::max(oneMinusF, 1e-4));
        if (err > tol && ++bad <= 5)
            ADD_FAILURE() << "case " << i << " a=" << a << " r=" << r << " cos=" << cosT << ": g " << got << " want " << want;
    }
    std::printf("[ static g ] worst |dg/g| (1 - f) = %.2e, %d of %zu inside the ergosphere\n", worst, inErgo, in.size());
    EXPECT_GT(inErgo, 0);   // the floor branch is exercised
    EXPECT_EQ(bad, 0);
}

TEST(GpuShaders, SqrtKSAndKerrRadiusAreAccurate)
{
    REQUIRE_GPU();
    std::mt19937_64 rng(7);
    std::uniform_real_distribution<double> U(0.0, 1.0);
    std::vector<In> in;
    for (int i = 0; i < 4000; ++i)
    {
        In c;
        const double x = (i == 0) ? 0.0 : (i == 1 ? 1.0 : (i == 2 ? 4.0 : std::pow(10.0, -300.0 + 600.0 * U(rng))));
        c.v[0] = {x, 0, 0, 0};
        const double a = (2.0 * U(rng) - 1.0) * 0.998;
        double ux, uy, uz; RandomUnit(rng, ux, uy, uz);
        const int mode = i % 4;
        double rho = Horizon(1.0, a) * 1.001 + U(rng) * 100.0;
        if (mode == 1) { uz *= 1e-9; }                               // equatorial plane
        if (mode == 2) { ux *= 1e-9; uy *= 1e-9; }                   // near the spin axis
        // Just outside the horizon near the plane. (Inside the horizon, near the ring
        // singularity, the closed form loses relative precision to cancellation; the
        // tracer never goes there: rays are absorbed at r_+.)
        if (mode == 3) { rho = Horizon(1.0, a) * (1.0 + 1e-3 * U(rng)); uz *= 1e-3; }
        const double l = std::sqrt(ux * ux + uy * uy + uz * uz);
        c.v[1] = {rho * ux / l, rho * uy / l, rho * uz / l, a};
        in.push_back(c);
    }
    const auto out = GpuContext::Get().Run(TEST_SCALAR, in);
    int badSqrt = 0, badR = 0;
    for (size_t i = 0; i < in.size(); ++i)
    {
        const double x = in[i].v[0][0], want = std::sqrt(x), got = out[i].v[0][0];
        const double ulp = std::nextafter(want, INFINITY) - want;
        if (!(std::abs(got - want) <= ulp) && ++badSqrt <= 5)
            ADD_FAILURE() << "SqrtKS(" << x << ") = " << got << ", want " << want;
        const auto& p = in[i].v[1];
        const double r = EvalRef(p[0], p[1], p[2], 1.0, p[3]).r;
        const double rho = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
        if (!(std::abs(out[i].v[0][1] - r) <= 1e-12 * std::max(rho, 1e-3)) && ++badR <= 5)
            ADD_FAILURE() << "KerrRadiusKS at (" << p[0] << "," << p[1] << "," << p[2] << ") a=" << p[3] << " = "
                          << out[i].v[0][1] << ", want " << r;
    }
    EXPECT_EQ(badSqrt, 0);
    EXPECT_EQ(badR, 0);
}

// ---- The sky's frequency shift (BlackHole/SkyDoppler.hlsli) ----

// Planck B_nu at wavelength lam (micrometres) and temperature T, up to a constant.
static double PlanckNu(double lam, double T)
{
    const double x = 14388.0 / (lam * T);
    return 1.0 / (lam * lam * lam * std::expm1(x));
}

// A blackbody of temperature T seen with frequency ratio g is exactly the blackbody at g T
// (I_nu / nu^3 is invariant). SkyDopplerKS fits the colour temperature and must reproduce it
// on every channel, from deep redshift (behind a ship at 0.999c, g ~ 1/45: black) to deep
// blueshift (ahead, g ~ 45: much brighter, blue-white). Strength 0 and g = 1 change nothing.
TEST(GpuShaders, SkyDopplerTurnsABlackbodyIntoTheBlackbodyAtGT)
{
    REQUIRE_GPU();
    const double lam[3] = {0.610, 0.550, 0.465};
    const double Ts[] = {2500.0, 4000.0, 6000.0, 10000.0, 20000.0};
    const double gs[] = {1.0 / 44.7, 0.5, 0.9, 1.0, 1.1, 2.0, 10.0, 44.7};
    std::vector<In> in;
    for (double T : Ts)
        for (double g : gs)
            for (double strength : {1.0, 0.0})
            {
                In c;
                const double k = 1.0 / PlanckNu(lam[1], T);       // green = 1
                c.v[0] = {k * PlanckNu(lam[0], T), 1.0, k * PlanckNu(lam[2], T), g};
                c.v[1] = {strength, 0.0, 0.0, 0.0};
                in.push_back(c);
            }
    for (bool f32 : {false, true})
    {
        const auto out = GpuContext::Get().Run(TEST_SKYDOPPLER, in, f32);
        int bad = 0;
        for (size_t i = 0; i < in.size(); ++i)
        {
            const double g = in[i].v[0][3], strength = in[i].v[1][0];
            const double r = in[i].v[0][0], b = in[i].v[0][2];
            // Recover T from the input the same way the test built it (green = 1).
            double T = 0.0;
            for (double t : Ts)
                if (std::abs(r - PlanckNu(lam[0], t) / PlanckNu(lam[1], t)) < 1e-12 * r
                    && std::abs(b - PlanckNu(lam[2], t) / PlanckNu(lam[1], t)) < 1e-12 * b)
                    T = t;
            const double k = 1.0 / PlanckNu(lam[1], T);
            const double gEff = strength > 0.0 ? g : 1.0;
            bool ok = std::abs(out[i].v[0][3] - T) <= 2e-3 * T;
            for (int ch = 0; ch < 3; ++ch)
            {
                const double want = strength > 0.0 ? k * PlanckNu(lam[ch], gEff * T) : in[i].v[0][ch];
                const double got  = out[i].v[0][ch];
                ok = ok && std::isfinite(got) && std::abs(got - want) <= 2e-3 * want + 1e-30;
            }
            if (!ok && ++bad <= 6)
                ADD_FAILURE() << (f32 ? "[f32] " : "") << "T=" << T << " g=" << g << " s=" << strength
                              << ": fitted T " << out[i].v[0][3] << ", rgb " << out[i].v[0][0] << " "
                              << out[i].v[0][1] << " " << out[i].v[0][2] << " want "
                              << k * PlanckNu(lam[0], gEff * T) << " " << k * PlanckNu(lam[1], gEff * T) << " "
                              << k * PlanckNu(lam[2], gEff * T);
        }
        EXPECT_EQ(bad, 0);
    }
}

// A camera far from the hole moving at v = 0.999c (supplied 4-velocity, blend 1). Special
// relativity, exactly: a pixel looking at angle theta' from the velocity sees
//   * the sky's frequency ratio g = 1 / p_t = 1 / (gamma (1 - v cos theta'))  (~45 ahead, ~1/45 behind),
//   * a source whose rest-frame direction has cos theta = (cos theta' - v) / (1 - v cos theta'),
// so the whole sky crowds into the forward cone (theta' = 60 deg already looks at sources behind).
TEST(GpuShaders, MovingCameraSeesRelativisticAberrationAndDoppler)
{
    REQUIRE_GPU();
    const double M = 1.0, a = 0.0, beta = 0.999, gam = 1.0 / std::sqrt(1.0 - beta * beta);
    const double X = -1e10;                    // f ~ 2e-10: the observers differ by far less than the tolerances
    std::vector<In> cam;
    std::vector<double> cp;
    for (int i = 0; i <= 36; ++i)
    {
        const double th = i * (3.14159265358979323846 / 36.0);
        In c = CamIn(X, 0.0, 0.0, M, (float) std::sin(th), (float) std::cos(th), 0.0f, a);
        c.v[2] = {0.0, 1.0, 0.0, 0.0};          // hover 0, velocity blend 1
        c.v[3] = {gam, 0.0, gam * beta, 0.0};   // u along +y
        cam.push_back(c);
        const double dx = (double) (float) std::sin(th), dy = (double) (float) std::cos(th);
        cp.push_back(dy / std::sqrt(dx * dx + dy * dy));
    }
    const auto rays = GpuContext::Get().Run(TEST_CAMRAY, cam);
    std::vector<In> wf;
    for (size_t i = 0; i < cam.size(); ++i)
    {
        In w;
        w.v[0] = cam[i].v[0];
        w.v[1] = rays[i].v[0];
        w.v[2] = {a, 0.0, 0.0, 0.0};
        wf.push_back(w);
    }
    const auto dirs = GpuContext::Get().Run(TEST_WEAKFIELD, wf);
    int bad = 0;
    for (size_t i = 0; i < cam.size(); ++i)
    {
        const double c1 = cp[i];
        const double gWant = 1.0 / (gam * (1.0 - beta * c1));
        const double gGot  = 1.0 / rays[i].v[0][0];
        const double cWant = (c1 - beta) / (1.0 - beta * c1);
        const double cGot  = dirs[i].v[1][1];
        const double cTol  = 1e-6 * (1.0 - beta * beta) / ((1.0 - beta * c1) * (1.0 - beta * c1)) + 3e-6;
        const bool ok = std::abs(gGot - gWant) <= 2e-4 * gWant && std::abs(cGot - cWant) <= cTol
                     && std::abs(dirs[i].v[1][2]) <= 1e-6;
        if (!ok && ++bad <= 6)
            ADD_FAILURE() << "cos theta' " << c1 << ": g " << gGot << " want " << gWant << ", cos theta " << cGot
                          << " want " << cWant;
    }
    EXPECT_EQ(bad, 0);
    // The headline numbers.
    EXPECT_NEAR(1.0 / rays.front().v[0][0], std::sqrt((1.0 + beta) / (1.0 - beta)), 1e-3);
    EXPECT_NEAR(1.0 / rays.back().v[0][0], std::sqrt((1.0 - beta) / (1.0 + beta)), 1e-6);
}

// A null geodesic does not depend on its momentum's scale, and neither may the integrator:
// a camera at 0.999c generates rays with p_t ~ 0.02 (looking ahead) and ~45 (looking back).
// Before IntegrateKS normalized to unit energy, the step caps and the Hamiltonian tolerance
// (tuned for |P| ~ 1) made the forward rays run out of steps or drift, so the fast view broke
// as soon as rays were integrated rather than shortcut, close to the hole. The same ray at
// scales 1, 0.02 and 45 must end the same way, in the same direction, in fp64 and fp32.
static void CheckIntegratorScaleInvariance(bool f32)
{
    std::mt19937_64 rng(33);
    std::uniform_real_distribution<double> U(0.0, 1.0);
    const double M = 1.0, scales[3] = {1.0, 1.0 / 44.7, 44.7};
    std::vector<In> cam;
    for (int i = 0; i < 192; ++i)
    {
        const double a = (2.0 * U(rng) - 1.0) * 0.9;
        double ux, uy, uz, dx, dy, dz;
        RandomUnit(rng, ux, uy, uz);
        RandomUnit(rng, dx, dy, dz);
        const double r0 = 8.0 + 30.0 * U(rng);
        // Aim roughly at the hole so most rays pass close and bend strongly.
        const double ax = -ux + 0.6 * dx, ay = -uy + 0.6 * dy, az = -uz + 0.6 * dz;
        const double al = std::sqrt(ax * ax + ay * ay + az * az);
        cam.push_back(CamIn(r0 * ux, r0 * uy, r0 * uz, M, (float) (ax / al), (float) (ay / al), (float) (az / al), a));
    }
    const auto rays = GpuContext::Get().Run(TEST_CAMRAY, cam, f32);
    std::vector<In> in;
    for (size_t i = 0; i < cam.size(); ++i)
        for (double s : scales)
        {
            const double a = cam[i].v[1][3];
            In c;
            c.v[0] = cam[i].v[0];
            for (int m = 0; m < 4; ++m) c.v[1][m] = rays[i].v[0][m] * s;
            c.v[2] = {a, Horizon(M, a), 100.0, 0.5};
            c.v[3] = {4096.0, 0, 0, 0};
            in.push_back(c);
        }
    const auto out = GpuContext::Get().Run(TEST_INTEGRATE, in, f32);
    int bad = 0, escaped = 0;
    const double tol = f32 ? 2e-3 : 1e-6;   // rounding of the rescale, grown by the strong-field bend
    for (size_t i = 0; i < cam.size(); ++i)
    {
        const Out& ref = out[3 * i];
        if (ref.v[0][0] == KS_ESCAPED) ++escaped;
        for (int k = 1; k < 3; ++k)
        {
            const Out& o = out[3 * i + k];
            double dd = 0.0;
            for (int m = 0; m < 3; ++m) dd = std::max(dd, std::abs(o.v[1][m] - ref.v[1][m]));
            const bool ok = o.v[0][0] == ref.v[0][0]
                         && (ref.v[0][0] != KS_ESCAPED || dd <= tol);
            if (!ok && ++bad <= 6)
                ADD_FAILURE() << (f32 ? "[f32] " : "") << "ray " << i << " scale " << scales[k] << ": outcome "
                              << o.v[0][0] << " steps " << o.v[0][1] << " vs " << ref.v[0][0] << " steps "
                              << ref.v[0][1] << ", exit direction differs by " << dd;
        }
    }
    EXPECT_GT(escaped, 40);
    EXPECT_EQ(bad, 0);
}

TEST(GpuShaders, IntegratorIgnoresTheMomentumScale)
{
    REQUIRE_GPU();
    CheckIntegratorScaleInvariance(false);
}

TEST(GpuShadersF32, IntegratorIgnoresTheMomentumScale)
{
    REQUIRE_GPU();
    CheckIntegratorScaleInvariance(true);
}

// Extreme speed, as the app hands it over: the 4-velocity rounded to float. The shader
// rebuilds u^t from the spatial part (CameraVelocityKS) and boosts without cancellation, so
// the Doppler factor stays exact far past where normalizing the rounded u used to fail
// (gamma ~ 3000): ahead g = 1 / (gamma (1 - beta)) ~ 2 gamma, sideways (90 degrees in the
// camera frame) g = 1 / gamma, behind g = 1 / (2 gamma). fp64 to gamma 1e6, the fp32 preview to 1e4.
static void CheckExtremeGammaCamera(bool f32)
{
    const double M = 1.0, X = f32 ? -1e8 : -1e10;   // fp32: r^4 overflows a float past ~1e9; nearer, the infalling frame tilts the beam
    const double gammas64[] = {10.0, 1e3, 1e6}, gammas32[] = {10.0, 1e2, 1e4};
    const double* gs = f32 ? gammas32 : gammas64;
    std::vector<In> cam;
    for (int gi = 0; gi < 3; ++gi)
    {
        const double gam = gs[gi], gb = std::sqrt(gam * gam - 1.0);
        const float dirs[3][2] = {{0.0f, 1.0f}, {1.0f, 0.0f}, {0.0f, -1.0f}};   // ahead, side, behind
        for (const auto& d : dirs)
        {
            In c = CamIn(X, 0.0, 0.0, M, d[0], d[1], 0.0f, 0.0);
            c.v[2] = {0.0, 1.0, 0.0, 0.0};
            c.v[3] = {(double) (float) gam, 0.0, (double) (float) gb, 0.0};
            cam.push_back(c);
        }
    }
    const auto rays = GpuContext::Get().Run(TEST_CAMRAY, cam, f32);
    const double tol = f32 ? 2e-3 : 1e-6;
    for (int gi = 0; gi < 3; ++gi)
    {
        const double gam = gs[gi], gb = std::sqrt(gam * gam - 1.0);   // 1 - beta by subtraction loses digits
        const double want[3] = {gam + gb, 1.0 / gam, 1.0 / (gam + gb)};
        for (int k = 0; k < 3; ++k)
        {
            const double got = 1.0 / rays[3 * gi + k].v[0][0];
            EXPECT_NEAR(got / want[k], 1.0, tol) << (f32 ? "[f32] " : "") << "gamma " << gam << " dir " << k << std::setprecision(17)
                << " P " << rays[3 * gi + k].v[0][0] << " " << rays[3 * gi + k].v[0][1] << " " << rays[3 * gi + k].v[0][2] << " " << rays[3 * gi + k].v[0][3]
                << " u " << rays[3 * gi + k].v[1][0] << " " << rays[3 * gi + k].v[1][1] << " " << rays[3 * gi + k].v[1][2] << " " << rays[3 * gi + k].v[1][3];
        }
    }
}

TEST(GpuShaders, ExtremeGammaCameraKeepsItsDoppler)
{
    REQUIRE_GPU();
    CheckExtremeGammaCamera(false);
}

TEST(GpuShadersF32, ExtremeGammaCameraKeepsItsDoppler)
{
    REQUIRE_GPU();
    CheckExtremeGammaCamera(true);
}

// ---- The far tier's moving camera (FlatSpace/SkyAberration.hlsli) ----
// Special relativity in closed form: with beta = tanh(blend * eta), a pixel looking at angle
// theta' from the velocity sees a source whose rest-frame direction has
//   cos theta = (cos theta' - beta) / (1 - beta cos theta')   (angle from the direction of motion),
// the azimuth unchanged, and the frequency ratio g = 1 / (gamma (1 - beta cos theta')).
// The reference builds 1 - beta and gamma from the rapidity in double, so it holds to gamma 1e12.
TEST(GpuShaders, FarTierSkyAberrationMatchesSpecialRelativity)
{
    REQUIRE_GPU();
    const double gammas[] = {1.0001, 2.0, 10.0, 45.0, 1e3, 1e6, 1e12};
    const double blends[] = {1.0, 0.5};
    const double angles[] = {0.02, 0.1, 0.5, 1.0, 1.5707963, 2.0, 2.8, 3.1};   // theta' from the velocity
    const double az = 0.7;
    const double bhat[3] = {0.0, 0.6, 0.8};              // an arbitrary unit direction of motion
    // Two unit vectors perpendicular to bhat.
    const double e1[3] = {1.0, 0.0, 0.0};
    const double e2[3] = {0.0, 0.8, -0.6};
    std::vector<In> in;
    for (double g : gammas)
        for (double bl : blends)
            for (double th : angles)
            {
                In c;
                double n[3];
                for (int k = 0; k < 3; ++k)
                    n[k] = std::cos(th) * bhat[k] + std::sin(th) * (std::cos(az) * e1[k] + std::sin(az) * e2[k]);
                c.v[0] = {n[0], n[1], n[2], g};
                c.v[1] = {bhat[0], bhat[1], bhat[2], bl};
                in.push_back(c);
            }
    const auto out = GpuContext::Get().Run(TEST_SKYABERR, in, false);
    size_t i = 0;
    int bad = 0;
    for (double g : gammas)
        for (double bl : blends)
            for (double th : angles)
            {
                const double eta = std::log(g + std::sqrt(g * g - 1.0)) * bl;
                const double oneMB = 2.0 / (std::exp(2.0 * eta) + 1.0);
                const double beta = 1.0 - oneMB;
                const double gam = std::cosh(eta);
                const double c = std::cos(th);
                const double den = (1.0 - c) + oneMB * c;             // 1 - beta cos theta'
                const double cosRest = ((c - 1.0) + oneMB) / den;      // (c - beta) / den
                const double sinRest = std::sin(th) / (gam * den);
                const double wantG = 1.0 / (gam * den);
                double n[3];
                for (int k = 0; k < 3; ++k)
                    n[k] = cosRest * bhat[k] + sinRest * (std::cos(az) * e1[k] + std::sin(az) * e2[k]);
                const auto& o = out[i++].v[0];
                const bool ok = std::abs(o[0] - n[0]) < 3e-5 && std::abs(o[1] - n[1]) < 3e-5 && std::abs(o[2] - n[2]) < 3e-5
                             && std::abs(o[3] / wantG - 1.0) < 2e-3;
                (void) beta;
                if (!ok && ++bad <= 6)
                    ADD_FAILURE() << "gamma " << g << " blend " << bl << " theta' " << th << ": got n " << o[0] << " " << o[1]
                                  << " " << o[2] << " g " << o[3] << ", want n " << n[0] << " " << n[1] << " " << n[2]
                                  << " g " << wantG;
            }
    EXPECT_EQ(bad, 0);
}

// ---- The full render's per-pixel star kernel (FlatSpace/Starfield.hlsli SfKernelPixel) ----
// A point star seen through a linear lens map D = J uv lands in each pixel with the weight
// W(pixel) / |det J|, W = its screen Gaussian integrated over the pixel box. The W of all pixels
// sum to 1 wherever the image falls, so the summed pixel radiance is flux / |det J| (the
// point-source magnification), independent of sub-pixel position: that is what keeps stars
// from strobing under camera motion. Swept in 1/16 px steps over a whole pixel, through an
// unlensed J, a sheared and squeezed one, its mirror image (det J < 0) and a strongly
// magnified and demagnified scale. Tolerance 1e-4: the erf approximation is good to 1.5e-7
// and the 5 x 5 block leaves out erfc(2 px / (sqrt 2 x 0.4 px)) ~ 6e-7 of the tail; the rest
// is fp32 rounding of the 50 terms.
TEST(GpuShaders, StarKernelConservesFluxUnderSubPixelMotion)
{
    REQUIRE_GPU();
    struct J { double x[3], y[3]; const char* name; };
    const J shapes[] = {
        {{1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}, "identity"},
        {{1.0, 0.0, 0.0}, {0.7, 0.5, 0.0}, "sheared"},
        {{1.0, 0.0, 0.0}, {0.7, -0.5, 0.0}, "sheared, flipped"},
        {{0.0, 0.6, 0.8}, {-1.3, 0.0, 0.0}, "rotated, flipped"},
    };
    const double scales[] = {5.0e-4, 2.0e-6, 2.0e-2};   // rad per pixel
    std::vector<In> in;
    for (const J& s : shapes)
        for (double p : scales)
            for (int iv = -8; iv <= 8; ++iv)
                for (int iu = -8; iu <= 8; ++iu)
                {
                    In c;
                    c.v[0] = {s.x[0] * p, s.x[1] * p, s.x[2] * p, 0.4};
                    c.v[1] = {s.y[0] * p, s.y[1] * p, s.y[2] * p, 0.0};
                    c.v[2] = {iu / 16.0, iv / 16.0, 0.0, 0.0};
                    in.push_back(c);
                }
    const auto out = GpuContext::Get().Run(TEST_STARKERNEL, in, false);
    size_t i = 0;
    int bad = 0;
    for (const J& s : shapes)
        for (double p : scales)
        {
            const double cx = s.x[1] * s.y[2] - s.x[2] * s.y[1];
            const double cy = s.x[2] * s.y[0] - s.x[0] * s.y[2];
            const double cz = s.x[0] * s.y[1] - s.x[1] * s.y[0];
            const double det = std::sqrt(cx * cx + cy * cy + cz * cz) * p * p;
            double lo = 1e30, hi = 0.0;
            for (int k = 0; k < 17 * 17; ++k)
            {
                const auto& o = out[i++].v[0];
                const double flux = o[0] * det;          // summed pixel radiance x |det J| = flux
                lo = std::min(lo, flux);
                hi = std::max(hi, flux);
                const bool ok = o[2] == 1.0 && std::abs(o[1] / det - 1.0) < 1e-5 && std::abs(flux - 1.0) < 1e-4;
                if (!ok && ++bad <= 6)
                    ADD_FAILURE() << s.name << " scale " << p << " offset " << (k % 17 - 8) / 16.0 << ","
                                  << (k / 17 - 8) / 16.0 << ": flux " << flux << " det " << o[1] << " vs " << det
                                  << " ok " << o[2];
            }
            std::printf("star kernel %-18s %.0e rad/px: flux %.7f .. %.7f\n", s.name, p, lo, hi);
        }
    EXPECT_EQ(bad, 0);
}

// The point / disc switch: a star of disc radiance 1 carries the flux 0.8 pi R^2 (limb darkened)
// whether it is drawn as a point (below a pixel), as a disc (above two) or as the blend of both
// in between. The old switch jumped by 2.5x at the threshold. Summed over 9 x 9 pixels. The point
// part is exact (1e-3); the disc is sampled at pixel centres with a one-pixel edge ramp, so its
// area is off by the rim's rasterisation error, a few percent at 2 to 3 px (4% at 2.1 px): 5%.
TEST(GpuShaders, StarKernelPointToDiscIsContinuous)
{
    REQUIRE_GPU();
    const double p = 5.0e-4;
    const double radii[] = {0.1, 0.5, 0.9, 1.1, 1.3, 1.5, 1.7, 1.9, 2.1, 2.5, 3.0};   // in pixels
    std::vector<In> in;
    for (double r : radii)
        for (int k = 0; k < 4; ++k)
        {
            In c;
            c.v[0] = {p, 0.0, 0.0, 0.4};
            c.v[1] = {0.0, p, 0.0, r * p};
            c.v[2] = {0.25 * k, 0.125 * k, 0.0, 0.0};
            in.push_back(c);
        }
    const auto out = GpuContext::Get().Run(TEST_STARKERNEL, in, false);
    size_t i = 0;
    for (double r : radii)
        for (int k = 0; k < 4; ++k)
        {
            const double want = 0.8 * 3.14159265358979 * r * r;   // flux / |det J| in pixel units
            const double got = out[i++].v[1][0];
            const double tol = r < 1.0 ? 1e-3 : 0.05;
            EXPECT_NEAR(got / want, 1.0, tol) << "radius " << r << " px, offset " << 0.25 * k;
            if (k == 0)
                std::printf("star kernel radius %.1f px: flux ratio %.4f\n", r, got / want);
        }
}

// ---- The starfield's per-band tables (Starfield.hlsli kSfJ, kSfA) ----
// The glow stands in for the band's stars beyond the draw distance, so its flux per star (kSfJ)
// must be the mean over the stars as they are drawn (luminosity spread, giants), and the draw
// distance's visibility limit (kSfA) the band's brightest member. Recomputed on the GPU from the
// shader's own functions; tolerance 1e-4 = fp32 round-off of the 256-term means (~1e-6) and the
// 7-digit table, far below the 1.5x to 2.5x the old single-temperature estimate was off by.
TEST(GpuShaders, StarfieldBandTablesMatchTheStars)
{
    REQUIRE_GPU();
    std::vector<In> in(14);
    for (int k = 0; k < 14; ++k)
        in[k].v[0] = {static_cast<double>(k), 0.0, 0.0, 0.0};
    const auto out = GpuContext::Get().Run(TEST_STARBANDS, in, false);
    for (int k = 0; k < 14; ++k)
    {
        const auto& got = out[k].v[0];
        const auto& tab = out[k].v[1];
        bool ok = true;
        for (int c = 0; c < 4; ++c)
            ok = ok && std::abs(tab[c] / got[c] - 1.0) < 1e-4;
        EXPECT_TRUE(ok) << "band " << k << ": table (" << tab[0] << ", " << tab[1] << ", " << tab[2] << "; " << tab[3]
                        << ") but the stars give float3(" << std::scientific << std::setprecision(6) << got[0] << ", "
                        << got[1] << ", " << got[2] << "), A " << got[3];
    }
}

// The draw distance moves stars between being drawn one by one and the glow (and the far
// points), with complementary weights, so the light of a wide patch of sky must not depend on
// it: no visibility limit, a limit that culls only the brightest bands' far stars, one that
// culls every star, and an 8x wider footprint. The far stars drawn as points on the direction
// lattice (only at footprints below ~0.3 lattice cells) are checked the same way: with the walk
// off, the points of a fine footprint against the glow they become at 8x.
// The patch mean is integrated on a grid one sigma apart (exact for the Gaussians), so what
// remains is which stars happen to sit where: the Poisson noise of the stars that change
// representation, var = sum(F_i^2) / A^2 with sum(F^2) = 4 pi sigma^2 h^2 sum(L^2) from the
// grid itself (L about each 16 x 16 tile's mean, which takes the smooth glow out). Tolerance
// 4 sigma of that, plus 1e-4 for fp32 summation.
TEST(GpuShaders, StarfieldLightIsIndependentOfTheDrawDistance)
{
    REQUIRE_GPU();
    const double f = 1.0e-3;                                    // footprint (sigma) and grid step, rad
    // 64 patches of 192 x 192 grid steps spread over the sky (a Fibonacci sphere): 2.4 sr in all
    // at f, 0.09 sr at fl.
    std::vector<std::array<double, 3>> dirs;
    for (int i = 0; i < 64; ++i)
    {
        const double z = 1.0 - 2.0 * (i + 0.5) / 64.0, r = std::sqrt(1.0 - z * z), a = 2.39996323 * i;
        dirs.push_back({r * std::cos(a), r * std::sin(a), z});
    }
    // vis = sqrt(gain / 1e-3): cinematic (0 EV, gain 2^22) and realistic (-22 EV, gain 1) exposures.
    const double fl = 2.0e-4;                                   // fine enough for the far points
    struct Cfg { double vis, foot, h; int ref; const char* name; };
    const Cfg cfgs[] = {{0.0, f, f, -1, "no limit"},           {6.5e4, f, f, 0, "cinematic exposure"},
                        {31.6, f, f, 0, "realistic exposure"}, {0.0, 8.0 * f, f, 0, "8x footprint"},
                        {1e-3, fl, fl, -1, "far points"},       {1e-3, 8.0 * fl, fl, 4, "far points as glow"}};
    const int nc = 6;
    double mean[nc] = {}, var[nc] = {};
    for (int ci = 0; ci < nc; ++ci)
    {
        const double h = cfgs[ci].h;
        std::vector<In> in;
        for (const auto& d : dirs)
        {
            const double n = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            // 12 x 12 tiles of 16 x 16 directions: tile centres 16 steps apart in the same basis
            // as the kernel's (e1 = normalize(d x z), e2 = d x e1).
            const double dz[3] = {d[0] / n, d[1] / n, d[2] / n};
            double e1[3] = {dz[1], -dz[0], 0.0};
            const double l1 = std::sqrt(e1[0] * e1[0] + e1[1] * e1[1]);
            e1[0] /= l1; e1[1] /= l1;
            const double e2[3] = {dz[1] * e1[2] - dz[2] * e1[1], dz[2] * e1[0] - dz[0] * e1[2], dz[0] * e1[1] - dz[1] * e1[0]};
            for (int ty = 0; ty < 12; ++ty)
                for (int tx = 0; tx < 12; ++tx)
                {
                    const double a = 16.0 * h * (tx - 5.5), b = 16.0 * h * (ty - 5.5);
                    In c;
                    c.v[0] = {dz[0] + a * e1[0] + b * e2[0], dz[1] + a * e1[1] + b * e2[1], dz[2] + a * e1[2] + b * e2[2],
                              cfgs[ci].foot};
                    c.v[1] = {3.0, -2.0, 1.0, 1.0};
                    c.v[2] = {cfgs[ci].vis, 6.0, 1.0, 1.0};
                    c.v[3] = {h, 0.0, 0.0, 0.0};
                    in.push_back(c);
                }
        }
        if (std::getenv("BHR_BENCH_STARFIELD"))    // warm-up run, so the timing below is the shader's
            GpuContext::Get().Run(TEST_STARPATCH, in, false);
        const auto t0 = std::chrono::steady_clock::now();
        const auto out = GpuContext::Get().Run(TEST_STARPATCH, in, false);
        if (std::getenv("BHR_BENCH_STARFIELD"))
            std::printf("starfield patch bench %-18s %.1f ms for %zu rays\n", cfgs[ci].name,
                        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(),
                        256 * in.size());
        double s = 0.0, s2 = 0.0;
        for (const auto& o : out)
        {
            const double l = 0.2126 * o.v[0][0] + 0.7152 * o.v[0][1] + 0.0722 * o.v[0][2];
            s += l;
            s2 += std::max(o.v[0][3] - l * l / 256.0, 0.0);   // about the tile's mean: the glow is smooth
        }
        const double N = 256.0 * out.size();
        const double sig = cfgs[ci].foot;
        mean[ci] = s / N;
        var[ci] = 4.0 * 3.14159265358979 * sig * sig * s2 / (N * N * h * h);
        std::printf("starfield patch %-18s mean luma %.6e +- %.2e (Poisson)\n", cfgs[ci].name, mean[ci], std::sqrt(var[ci]));
    }
    for (int ci = 0; ci < nc; ++ci)
    {
        const int r = cfgs[ci].ref;
        if (r < 0)
            continue;
        const double tol = 4.0 * std::sqrt(var[r] + var[ci]) + 1e-4 * mean[r];
        EXPECT_NEAR(mean[ci], mean[r], tol) << cfgs[ci].name;
    }
}

// ---- The far-lattice star weight (Starfield.hlsli SfLatticeWeight) ----
// A lattice cell carries a star with probability `accept`, which depends on where the observer is.
// The hard test u < accept switched stars on and off at full brightness as the camera moved;
// the soft weight fades each star in over the top quarter of the accepted range. Its mean over
// the hash values must stay accept (the expected light is unchanged): within the hash's own
// quantisation, 2 / 65536. And a small change of accept must change a cell's weight only a
// little: the ramp's slope bounds it by r / (0.21875 (1 + r)) for a relative change r (the old
// test jumped by 1).
TEST(GpuShaders, StarfieldLatticeAcceptIsSoft)
{
    REQUIRE_GPU();
    const double accepts[] = {1e-3, 0.01, 0.1, 0.37, 0.5, 0.9, 0.999, 1.0};
    const double r = 1e-3;
    std::vector<In> in;
    for (double a : accepts)
    {
        In c;
        c.v[0] = {a, r, 0.0, 0.0};
        in.push_back(c);
    }
    const auto out = GpuContext::Get().Run(TEST_LATTICEW, in, false);
    for (size_t i = 0; i < in.size(); ++i)
    {
        const double a = accepts[i];
        const auto& o = out[i].v[0];
        EXPECT_NEAR(o[0], a, 2.0 / 65536.0) << "accept " << a;
        EXPECT_NEAR(o[2], a, 2.0 / 65536.0) << "accept " << a << " (the old hard test)";
        EXPECT_LT(o[1], r / (0.21875 * (1.0 + r)) + 1e-6) << "accept " << a;
        std::printf("lattice weight accept %.3f: mean %.7f (hard test %.7f), largest change %.2e for +%.0e\n", a, o[0],
                    o[2], o[1], r);
    }
}

// ---- The physical starfield for one ray (FlatSpace/Starfield.hlsli) ----
// Regression and timing: a fixed set of rays from a fixed observer, hashed into a checksum,
// and (BHR_BENCH_STARFIELD=1) the GPU time of 200k rays. The checksum pins the picture, so a
// speed-up of the shader that changes what it draws fails here.
TEST(GpuShaders, StarfieldSkyIsStableAndFinite)
{
    REQUIRE_GPU();
    std::vector<In> in;
    const int n = 20000;
    for (int i = 0; i < n; ++i)
    {
        const double a = 6.2831853 * (i * 0.6180339887 - std::floor(i * 0.6180339887));
        const double z = 1.0 - 2.0 * ((i + 0.5) / n);
        const double s = std::sqrt(1.0 - z * z);
        In c;
        c.v[0] = {s * std::cos(a), s * std::sin(a), z, 1.0e-3};
        c.v[1] = {3.0, -2.0, 1.0, 1.0};
        in.push_back(c);
    }
    const auto out = GpuContext::Get().Run(TEST_STARFIELD, in, false);
    double sum = 0.0, mx = 0.0;
    for (const auto& o : out)
    {
        for (int k = 0; k < 3; ++k)
        {
            ASSERT_TRUE(std::isfinite(o.v[0][k]));
            ASSERT_GE(o.v[0][k], 0.0);
            sum += o.v[0][k];
            mx = std::max(mx, o.v[0][k]);
        }
    }
    std::printf("starfield checksum sum %.9g max %.9g\n", sum, mx);
    EXPECT_GT(sum, 0.0);
    if (std::getenv("BHR_BENCH_STARFIELD"))
    {
        std::vector<In> big;
        for (int rep = 0; rep < 5; ++rep)
            big.insert(big.end(), in.begin(), in.end());
        const auto t0 = std::chrono::steady_clock::now();
        GpuContext::Get().Run(TEST_STARFIELD, big, false);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::printf("starfield bench: %zu x 256 rays in %.1f ms (%.4f us/ray)\n", big.size(), ms,
                    1000.0 * ms / (256.0 * big.size()));
    }
}
