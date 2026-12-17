#include "PostProcessGpu/HeadlessGpuPost.h"

#include "PostProcessGpu/GpuPostChain.h"
#include "Renderer/Buffer.h"
#include "Renderer/DescriptorAllocator.h"
#include "Renderer/DisplayPass.h"
#include "Renderer/Image.h"
#include "Renderer/VkHelpers.h"

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.h>

#include <cstdlib>
#include <cstring>

namespace bhr {

using geo::Half4;

struct HeadlessGpuPost::Impl
{
    bool             ok = false;
    std::string      deviceName;
    VkInstance       inst = VK_NULL_HANDLE;
    VkPhysicalDevice phys = VK_NULL_HANDLE;
    VkDevice         dev = VK_NULL_HANDLE;
    VkQueue          queue = VK_NULL_HANDLE;
    uint32_t         qf = 0;
    float            tsPeriod = 1.0f;
    VmaAllocator     alloc = VK_NULL_HANDLE;
    VkQueryPool      query = VK_NULL_HANDLE;
    DescriptorAllocator descriptors;
    std::string      shaderDir;
    std::unique_ptr<GpuPostChain> chain;
    std::unique_ptr<Image>        input;
    std::unique_ptr<DisplayPass>  display;   // the preview display transform, on first use
    Buffer up, down;
    void*  upMapped = nullptr;
    void*  downMapped = nullptr;
    int    w = 0, h = 0;

    void Release()
    {
        if (display) { display->Destroy(dev, alloc); display.reset(); }
        if (chain) { chain->Shutdown(); chain.reset(); }
        if (input) { input->Destroy(alloc, dev); input.reset(); }
        if (upMapped) { up.Unmap(alloc); up.Destroy(alloc); upMapped = nullptr; }
        if (downMapped) { down.Unmap(alloc); down.Destroy(alloc); downMapped = nullptr; }
        w = h = 0;
    }

    void Prepare(int nw, int nh)
    {
        if (chain && w == nw && h == nh) return;
        Release();
        w = nw; h = nh;
        const VkDeviceSize bytes = static_cast<VkDeviceSize>(w) * h * sizeof(Half4);
        input = std::make_unique<Image>();
        input->Create(alloc, dev, w, h, VK_FORMAT_R16G16B16A16_SFLOAT,
                      VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        up.Create(alloc, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_MEMORY_USAGE_CPU_ONLY);
        down.Create(alloc, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VMA_MEMORY_USAGE_GPU_TO_CPU);
        upMapped = up.Map(alloc);
        downMapped = down.Map(alloc);
        OneShot shot = BeginOneShot(dev, queue, qf);
        CmdImageBarrier(shot.cmd, input->GetImage(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                        VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                        VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
        EndOneShot(shot);

        GpuPostContext ctx;
        ctx.device = dev; ctx.allocator = alloc; ctx.descriptors = &descriptors;
        ctx.cache = nullptr; ctx.queue = queue; ctx.queueFamily = qf;
        ctx.shaderDir = shaderDir;
        chain = std::make_unique<GpuPostChain>();
        chain->Init(ctx, {static_cast<uint32_t>(w), static_cast<uint32_t>(h)}, input->GetView());
    }
};

HeadlessGpuPost::HeadlessGpuPost() : m(std::make_unique<Impl>()) {}

HeadlessGpuPost::~HeadlessGpuPost()
{
    if (!m->dev) { if (m->inst) vkDestroyInstance(m->inst, nullptr); return; }
    vkDeviceWaitIdle(m->dev);
    m->Release();
    if (m->query) vkDestroyQueryPool(m->dev, m->query, nullptr);
    m->descriptors.Shutdown(m->dev);
    if (m->alloc) vmaDestroyAllocator(m->alloc);
    vkDestroyDevice(m->dev, nullptr);
    if (m->inst) vkDestroyInstance(m->inst, nullptr);
}

bool HeadlessGpuPost::Ok() const { return m->ok; }
const std::string& HeadlessGpuPost::DeviceName() const { return m->deviceName; }

bool HeadlessGpuPost::Init(const std::string& shaderDir, std::string* why)
{
    auto fail = [&](const char* msg) { if (why) *why = msg; return false; };
    m->shaderDir = shaderDir;
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "BlackHoleGpuPost"; app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    if (vkCreateInstance(&ici, nullptr, &m->inst) != VK_SUCCESS) return fail("no Vulkan 1.3 instance");
    uint32_t n = 0;
    vkEnumeratePhysicalDevices(m->inst, &n, nullptr);
    std::vector<VkPhysicalDevice> devs(n);
    vkEnumeratePhysicalDevices(m->inst, &n, devs.data());
    const char* want = std::getenv("BHR_GPU");
    if (!want) want = std::getenv("BHR_TEST_GPU");
    int best = -1;
    for (VkPhysicalDevice d : devs)
    {
        VkPhysicalDeviceProperties p{};
        vkGetPhysicalDeviceProperties(d, &p);
        if (p.apiVersion < VK_API_VERSION_1_3) continue;
        if (want && std::string(p.deviceName).find(want) == std::string::npos) continue;
        const int score = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3
                        : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2 : 1;
        if (score > best) { best = score; m->phys = d; m->tsPeriod = p.limits.timestampPeriod; m->deviceName = p.deviceName; }
    }
    if (!m->phys) return fail("no Vulkan 1.3 device");
    uint32_t qn = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(m->phys, &qn, nullptr);
    std::vector<VkQueueFamilyProperties> qfp(qn);
    vkGetPhysicalDeviceQueueFamilyProperties(m->phys, &qn, qfp.data());
    m->qf = UINT32_MAX;
    for (uint32_t i = 0; i < qn; ++i)
        if ((qfp[i].queueFlags & VK_QUEUE_COMPUTE_BIT) && qfp[i].timestampValidBits > 0) { m->qf = i; break; }
    if (m->qf == UINT32_MAX) return fail("no compute queue with timestamps");

    VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    f13.synchronization2 = VK_TRUE;
    f13.maintenance4 = VK_TRUE;   // required of 1.3; ComputePass frees unused set layouts
    const float prio = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = m->qf; qci.queueCount = 1; qci.pQueuePriorities = &prio;
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.pNext = &f13;
    dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci;
    if (vkCreateDevice(m->phys, &dci, nullptr, &m->dev) != VK_SUCCESS) return fail("vkCreateDevice failed");
    vkGetDeviceQueue(m->dev, m->qf, 0, &m->queue);

    VmaAllocatorCreateInfo ai{};
    ai.physicalDevice = m->phys; ai.device = m->dev; ai.instance = m->inst;
    ai.vulkanApiVersion = VK_API_VERSION_1_3;
    if (vmaCreateAllocator(&ai, &m->alloc) != VK_SUCCESS) return fail("vmaCreateAllocator failed");
    m->descriptors.Init(m->dev, 64);

    VkQueryPoolCreateInfo qpi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    qpi.queryType = VK_QUERY_TYPE_TIMESTAMP; qpi.queryCount = 2;
    vkCreateQueryPool(m->dev, &qpi, nullptr, &m->query);
    m->ok = true;
    return true;
}

std::vector<Half4> HeadlessGpuPost::Run(const post::PostProcessSettings& s, int w, int h,
                                        const std::vector<Half4>& in, double* gpuMs, uint32_t* approx)
{
    std::vector<Half4> out;
    if (!m->ok || w <= 0 || h <= 0 || in.size() < static_cast<size_t>(w) * h) return out;
    m->Prepare(w, h);
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(w) * h * sizeof(Half4);
    std::memcpy(m->upMapped, in.data(), bytes);
    m->up.Flush(m->alloc);   // persistently mapped: make the host write visible

    OneShot shot = BeginOneShot(m->dev, m->queue, m->qf);
    VkCommandBuffer cmd = shot.cmd;
    vkCmdResetQueryPool(cmd, m->query, 0, 2);
    CmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkBufferImageCopy r{};
    r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    r.imageExtent = {static_cast<uint32_t>(w), static_cast<uint32_t>(h), 1};
    vkCmdCopyBufferToImage(cmd, m->up.GetBuffer(), m->input->GetImage(), VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    CmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT);
    vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, m->query, 0);
    m->chain->Record(cmd, {static_cast<uint32_t>(w), static_cast<uint32_t>(h)}, s, s.frameIndex);
    vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, m->query, 1);
    CmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    vkCmdCopyImageToBuffer(cmd, m->chain->GetOutputImage(), VK_IMAGE_LAYOUT_GENERAL, m->down.GetBuffer(), 1, &r);
    CmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
    if (!EndOneShot(shot)) return out;

    out.resize(static_cast<size_t>(w) * h);
    m->down.Invalidate(m->alloc);   // the device's copy, visible to the host
    std::memcpy(out.data(), m->downMapped, bytes);
    if (gpuMs)
    {
        uint64_t t[2] = {};
        vkGetQueryPoolResults(m->dev, m->query, 0, 2, sizeof(t), t, sizeof(uint64_t),
                              VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
        *gpuMs = static_cast<double>(t[1] - t[0]) * m->tsPeriod * 1e-6;
    }
    if (approx) *approx = m->chain->LastApproximations();
    return out;
}

std::vector<Half4> HeadlessGpuPost::RunPreviewDisplay(const DisplayParams& p, int w, int h, const std::vector<Half4>& in,
                                                      int activeW, int activeH)
{
    std::vector<Half4> out;
    if (!m->ok || w <= 0 || h <= 0 || in.size() < static_cast<size_t>(w) * h) return out;
    m->Prepare(w, h);
    const VkExtent2D full{static_cast<uint32_t>(w), static_cast<uint32_t>(h)};
    if (!m->display)
    {
        m->display = std::make_unique<DisplayPass>();
        m->display->Create(m->dev, nullptr, m->shaderDir + "/Composite/PreviewDisplay.spv");
        m->display->Bind(m->dev, m->alloc, m->descriptors, m->input->GetView(), full);
    }
    const VkExtent2D active{activeW > 0 ? static_cast<uint32_t>(activeW) : full.width,
                            activeH > 0 ? static_cast<uint32_t>(activeH) : full.height};
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(w) * h * sizeof(Half4);
    std::memcpy(m->upMapped, in.data(), bytes);
    std::memset(m->downMapped, 0, bytes);
    m->up.Flush(m->alloc);
    m->down.Flush(m->alloc);

    OneShot shot = BeginOneShot(m->dev, m->queue, m->qf);
    VkCommandBuffer cmd = shot.cmd;
    CmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkBufferImageCopy r{};
    r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    r.imageExtent = {full.width, full.height, 1};
    vkCmdCopyBufferToImage(cmd, m->up.GetBuffer(), m->input->GetImage(), VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    m->display->Record(cmd, active, p);   // makes the upload visible itself; ends in TRANSFER_SRC
    r.imageExtent = {active.width, active.height, 1};
    r.bufferRowLength = full.width;
    vkCmdCopyImageToBuffer(cmd, m->display->GetImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m->down.GetBuffer(), 1, &r);
    CmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
    if (!EndOneShot(shot)) return out;

    out.resize(static_cast<size_t>(w) * h);
    m->down.Invalidate(m->alloc);   // the device's copy, visible to the host
    std::memcpy(out.data(), m->downMapped, bytes);
    return out;
}

} // namespace bhr
