#include "ImGuiBackend.h"
#include "Cabin.h"
#include "Utils/PixelConversion.h"
#include "Renderer/VkHelpers.h"
#include "UiKit.h"
#include "Assets/ImageLoader.h"
#include "Renderer/Buffer.h"
#include "Renderer/Renderer.h"
#include "Utils/Log.h"

#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>
#include <implot.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <initializer_list>

namespace bhr {

namespace {

float ContentScale(GLFWwindow* window)
{
    float sx = 1.0f, sy = 1.0f;
    glfwGetWindowContentScale(window, &sx, &sy);
    return std::clamp(sx, 1.0f, 3.0f);
}

} // namespace

ImGuiBackend::ImGuiBackend() = default;

ImGuiBackend::~ImGuiBackend()
{
    Shutdown();
}

void ImGuiBackend::LoadFonts()
{
    ui::LoadFonts();
}

void ImGuiBackend::Init(GLFWwindow* window, Renderer& renderer)
{
    m_window = window;
    m_renderer = &renderer;
    m_device = renderer.GetDevice();

    // Descriptor pool for ImGui's font atlas and the GUI textures.
    const std::array<VkDescriptorPoolSize, 1> poolSizes = {{
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 100 },
    }};

    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    poolInfo.maxSets = 100;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = poolSizes.data();
    vkCreateDescriptorPool(m_device, &poolInfo, nullptr, &m_pool);

    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sci.maxLod = VK_LOD_CLAMP_NONE;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    vkCreateSampler(m_device, &sci, nullptr, &m_sampler);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImPlot::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = "user/imgui.ini";      // window layout lives with the other user state
    {
        std::error_code ec;
        std::filesystem::create_directories("user", ec);
    }
#ifdef IMGUI_HAS_DOCK
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
#endif
    LoadFonts();
    m_scale = ContentScale(window);
    ui::ApplyStyle(m_scale);

    ImGui_ImplGlfw_InitForVulkan(window, true);

    ImGui_ImplVulkan_InitInfo initInfo{};
    initInfo.Instance = renderer.GetInstance();
    initInfo.PhysicalDevice = renderer.GetPhysicalDevice();
    initInfo.Device = m_device;
    initInfo.QueueFamily = renderer.GetQueueFamily();
    initInfo.Queue = renderer.GetGraphicsQueue();
    initInfo.DescriptorPool = m_pool;
    initInfo.MinImageCount = 2;
    initInfo.ImageCount = 3;
    initInfo.UseDynamicRendering = true;

    auto format = renderer.GetUiFormat();   // fixed for the run, whatever the swapchain is
    initInfo.PipelineInfoMain.PipelineRenderingCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR;
    initInfo.PipelineInfoMain.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
    initInfo.PipelineInfoMain.PipelineRenderingCreateInfo.pColorAttachmentFormats = &format;

    ImGui_ImplVulkan_Init(&initInfo);

    m_initialized = true;
    LOG_INFO("ImGui {} initialized (scale {:.2f})", IMGUI_VERSION, m_scale);
}

void ImGuiBackend::Shutdown()
{
    if (!m_initialized) return;

    vkDeviceWaitIdle(m_device);
    m_cabin.reset();
    for (OwnedTexture& t : m_textures)
    {
        ImGui_ImplVulkan_RemoveTexture(t.set);
        vkDestroyImageView(m_device, t.view, nullptr);
        vmaDestroyImage(m_renderer->GetAllocator(), t.image, t.allocation);
    }
    m_textures.clear();

    ImGui_ImplVulkan_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImPlot::DestroyContext();
    ImGui::DestroyContext();

    if (m_sampler != VK_NULL_HANDLE)
    {
        vkDestroySampler(m_device, m_sampler, nullptr);
        m_sampler = VK_NULL_HANDLE;
    }
    if (m_pool != VK_NULL_HANDLE)
    {
        vkDestroyDescriptorPool(m_device, m_pool, nullptr);
        m_pool = VK_NULL_HANDLE;
    }

    m_initialized = false;
}

void ImGuiBackend::NewFrame(FrameHook afterPlatform, void* context)
{
    const float scale = ContentScale(m_window);
    if (scale != m_scale)
    {
        m_scale = scale;
        ui::ApplyStyle(scale);
    }
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    if (afterPlatform)
        afterPlatform(context);
    ImGui::NewFrame();
}

void ImGuiBackend::DrawCabin(const CabinPose& pose)
{
    if (!pose.visible) return;
    if (!m_cabin) m_cabin = std::make_unique<Cabin>();
    m_cabin->Draw(*m_renderer,pose);
}

void ImGuiBackend::Render(VkCommandBuffer cmd, VkImageView targetView, VkExtent2D extent)
{
    ImGui::Render();
    RenderAgain(cmd, targetView, extent, false);
}

void ImGuiBackend::RenderAgain(VkCommandBuffer cmd, VkImageView targetView, VkExtent2D extent, bool clear)
{
    ImDrawData* data = ImGui::GetDrawData();
    if (!data)
        return;
    VkRenderingAttachmentInfo colorAttachment{};
    colorAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    colorAttachment.imageView = targetView;
    colorAttachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colorAttachment.loadOp = clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
    colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;      // clearValue is zero: transparent

    VkRenderingInfo renderInfo{};
    renderInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    renderInfo.renderArea = {{0, 0}, extent};
    renderInfo.layerCount = 1;
    renderInfo.colorAttachmentCount = 1;
    renderInfo.pColorAttachments = &colorAttachment;

    vkCmdBeginRendering(cmd, &renderInfo);
    ImGui_ImplVulkan_RenderDrawData(data, cmd);
    vkCmdEndRendering(cmd);
}

GuiTexture ImGuiBackend::LoadTexture(const std::string& path)
{
    GuiTexture out;
    std::error_code ec;
    if (!m_initialized || !std::filesystem::exists(path, ec))
    {
        LOG_WARN("GUI texture not found: {}", path);
        return out;
    }
    HdrImage img;
    try
    {
        img = ImageLoader::Load(path);      // linear RGBA float
    }
    catch (const std::exception& e)
    {
        LOG_WARN("GUI texture {}: {}", path, e.what());
        return out;
    }
    if (img.width <= 0 || img.height <= 0 || img.pixels.empty())
    {
        LOG_WARN("GUI texture {} could not be decoded", path);
        return out;
    }

    VmaAllocator allocator = m_renderer->GetAllocator();
    const uint32_t w = static_cast<uint32_t>(img.width), h = static_cast<uint32_t>(img.height);
    uint32_t mips = 1;
    for (uint32_t m = std::max(w, h); m > 1; m >>= 1) ++mips;

    OwnedTexture tex;
    {
        VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ii.imageType = VK_IMAGE_TYPE_2D;
        ii.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        ii.extent = {w, h, 1};
        ii.mipLevels = mips;
        ii.arrayLayers = 1;
        ii.samples = VK_SAMPLE_COUNT_1_BIT;
        ii.tiling = VK_IMAGE_TILING_OPTIMAL;
        ii.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        VmaAllocationCreateInfo ai{};
        ai.usage = VMA_MEMORY_USAGE_GPU_ONLY;
        if (vmaCreateImage(allocator, &ii, &ai, &tex.image, &tex.allocation, nullptr) != VK_SUCCESS)
        {
            LOG_WARN("GUI texture {}: image allocation failed", path);
            return out;
        }
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = tex.image;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = ii.format;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mips, 0, 1};
        vkCreateImageView(m_device, &vi, nullptr, &tex.view);
    }

    Buffer staging;
    const size_t texels = static_cast<size_t>(w) * h;
    staging.Create(allocator, texels * sizeof(geo::Half4), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_MEMORY_USAGE_CPU_ONLY);
    geo::PackHalfPixels(img.pixels, {static_cast<geo::Half4*>(staging.Map(allocator)), texels});
    staging.Unmap(allocator);

    // One-time synchronous upload.
    OneShot shot = BeginOneShot(m_device, m_renderer->GetGraphicsQueue(), m_renderer->GetQueueFamily());
    VkCommandBuffer cmd = shot.cmd;

    auto barrier = [&](uint32_t level, uint32_t count, VkImageLayout from, VkImageLayout to,
                       VkAccessFlags srcAccess, VkAccessFlags dstAccess,
                       VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = tex.image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, count, 0, 1};
        b.oldLayout = from;
        b.newLayout = to;
        b.srcAccessMask = srcAccess;
        b.dstAccessMask = dstAccess;
        vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &b);
    };
    const VkPipelineStageFlags xfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
    barrier(0, mips, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, xfer);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {w, h, 1};
    vkCmdCopyBufferToImage(cmd, staging.GetBuffer(), tex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    // Each level is a filtered blit of the one above it.
    int32_t mw = static_cast<int32_t>(w), mh = static_cast<int32_t>(h);
    for (uint32_t level = 1; level < mips; ++level)
    {
        barrier(level - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, xfer, xfer);
        const int32_t nw = std::max(1, mw / 2), nh = std::max(1, mh / 2);
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, 1};
        blit.srcOffsets[1] = {mw, mh, 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
        blit.dstOffsets[1] = {nw, nh, 1};
        vkCmdBlitImage(cmd, tex.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, tex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       1, &blit, VK_FILTER_LINEAR);
        barrier(level - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT, xfer, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        mw = nw;
        mh = nh;
    }
    barrier(mips - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, xfer, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    if (!EndOneShot(shot))
        LOG_WARN("GUI texture upload failed: {}", path);
    staging.Destroy(allocator);

    tex.set = ImGui_ImplVulkan_AddTexture(m_sampler, tex.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    out.id = static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(tex.set));
    out.width = img.width;
    out.height = img.height;
    m_textures.push_back(tex);
    return out;
}

} // namespace bhr
