// Renderer/RendererOutput.cpp - the swapchain's output mode: which format / colour space
// pairs the surface offers, recreating the swapchain in the requested one, the encode pass
// of a deeper or HDR swapchain (Renderer/OutputEncodePass) and the HDR10 metadata.

#include "Renderer.h"
#include "Platform/Window.h"
#include "Utils/Log.h"

#include <cstdint>
#include <exception>
#include <vector>

namespace bhr {

namespace {

bool IsSrgbFormat(VkFormat f) { return f == VK_FORMAT_B8G8R8A8_SRGB || f == VK_FORMAT_R8G8B8A8_SRGB; }

// The mode a built swapchain is in. Anything the encode pass cannot write is the 8-bit path.
OutputMode ModeOf(VkFormat format, VkColorSpaceKHR space)
{
    const bool ten  = format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || format == VK_FORMAT_A2R10G10B10_UNORM_PACK32;
    const bool half = format == VK_FORMAT_R16G16B16A16_SFLOAT;
    if (space == VK_COLOR_SPACE_HDR10_ST2084_EXT && ten)
        return OutputMode::Hdr10;
    if (space == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT && half)
        return OutputMode::ScRgb16;
    if (space == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR && ten)
        return OutputMode::Sdr10;
    if (space == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR && half)
        return OutputMode::Sdr16;
    return OutputMode::Sdr8;
}

OutputEncoding EncodingOf(OutputMode m)
{
    switch (m)
    {
    case OutputMode::ScRgb16: return OutputEncoding::ScRgb;
    case OutputMode::Hdr10:   return OutputEncoding::Hdr10;
    default:                  return OutputEncoding::Srgb;
    }
}

} // namespace

std::vector<SurfaceFormat> Renderer::SurfaceFormats() const
{
    const VkPhysicalDevice phys = m_device.GetPhysicalDevice();
    const VkSurfaceKHR surface = m_context.GetSurface();
    uint32_t n = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(phys, surface, &n, nullptr);
    std::vector<VkSurfaceFormatKHR> listed(n);
    vkGetPhysicalDeviceSurfaceFormatsKHR(phys, surface, &n, listed.data());

    std::vector<SurfaceFormat> out;
    for (const VkSurfaceFormatKHR& f : listed)
    {
        const bool sdr8 = f.format == Swapchain::kSdr8.format && f.colorSpace == Swapchain::kSdr8.colorSpace;
        const bool deep = !m_deepFailed && IsSrgbFormat(m_uiFormat)
                       && (f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR || m_context.HasSwapchainColourSpaces())
                       && ModeOf(f.format, f.colorSpace) != OutputMode::Sdr8
                       && OutputEncodePass::CanWrite(phys, f.format);
        if (sdr8 || deep)
            out.push_back({static_cast<uint32_t>(f.format), static_cast<uint32_t>(f.colorSpace)});
    }
    return out;
}

void Renderer::RequestOutput(const OutputChoice& choice)
{
    VkSurfaceFormatKHR want{static_cast<VkFormat>(choice.surface.format),
                            static_cast<VkColorSpaceKHR>(choice.surface.colourSpace)};
    if (m_deepFailed || choice.mode == OutputMode::Sdr8)
        want = Swapchain::kSdr8;
    if (want.format == m_wantSurface.format && want.colorSpace == m_wantSurface.colorSpace)
        return;
    LOG_INFO("Output: {} requested ({})", ToString(choice.mode), choice.reason);
    m_wantSurface   = want;
    m_pendingOutput = true;
}

void Renderer::SetOutputWhite(float paperWhiteNits, float uiWhiteNits)
{
    m_paperWhiteNits = paperWhiteNits > 0.0f ? paperWhiteNits : 80.0f;
    m_uiWhiteNits    = uiWhiteNits > 0.0f ? uiWhiteNits : m_paperWhiteNits;
}

void Renderer::SetDisplayLuminance(float peakNits, float minNits)
{
    if (peakNits == m_peakNits && minNits == m_minNits)
        return;
    m_peakNits = peakNits;
    m_minNits  = minNits;
    if (m_outputMode == OutputMode::Hdr10)
        ApplyHdrMetadata();
}

void Renderer::RecreateSwapchain()
{
    const uint32_t w = m_window->GetWidth(), h = m_window->GetHeight();
    try
    {
        m_swapchain.Recreate(m_context, m_device, w, h, m_wantSurface);
    }
    catch (const std::exception& e)
    {
        if (m_wantSurface.format == Swapchain::kSdr8.format && m_wantSurface.colorSpace == Swapchain::kSdr8.colorSpace)
            throw;
        LOG_WARN("Output: the swapchain could not be built in format {} / colour space {} ({}); 8-bit sRGB for "
                 "the rest of the run", static_cast<int>(m_wantSurface.format), static_cast<int>(m_wantSurface.colorSpace),
                 e.what());
        m_deepFailed  = true;
        m_wantSurface = Swapchain::kSdr8;
        m_swapchain.Recreate(m_context, m_device, w, h, m_wantSurface);
    }

    OutputMode mode = ModeOf(m_swapchain.GetFormat(), m_swapchain.GetColorSpace());
    // A pair SurfaceFormats would not offer: the 8-bit path, which presents any format.
    if (mode != OutputMode::Sdr8
        && !(IsSrgbFormat(m_uiFormat) && OutputEncodePass::CanWrite(m_device.GetPhysicalDevice(), m_swapchain.GetFormat())))
        mode = OutputMode::Sdr8;
    if (mode != OutputMode::Sdr8)
        m_encode.Configure(m_device.GetDevice(), m_allocator, m_descriptorAllocator, &m_pipelineCache,
                           m_swapchain.GetFormat(), m_uiFormat, m_swapchain.GetExtent());
    else
        m_encode.reset();
    if (mode != m_outputMode)
        LOG_INFO("Output: {} (swapchain format {}, colour space {})", ToString(mode),
                 static_cast<int>(m_swapchain.GetFormat()), static_cast<int>(m_swapchain.GetColorSpace()));
    m_outputMode = mode;
    if (mode == OutputMode::Hdr10)
        ApplyHdrMetadata();
}

void Renderer::EncodeOutput(VkCommandBuffer cmd)
{
    m_encode.Record(cmd, m_swapchain.GetImage(m_imageIndex),
                    {.encoding = EncodingOf(m_outputMode), .sceneWhite = m_paperWhiteNits, .uiWhite = m_uiWhiteNits});
}

// BT.2020 primaries, D65, the display's luminance; our curves never exceed the peak, so it is
// also the content light level, and paper white stands for the frame average.
void Renderer::ApplyHdrMetadata()
{
    if (!m_device.HasHdrMetadata())
        return;
    const auto setMetadata = reinterpret_cast<PFN_vkSetHdrMetadataEXT>(
        vkGetDeviceProcAddr(m_device.GetDevice(), "vkSetHdrMetadataEXT"));
    if (!setMetadata)
        return;
    VkHdrMetadataEXT md{};
    md.sType                     = VK_STRUCTURE_TYPE_HDR_METADATA_EXT;
    md.displayPrimaryRed         = {0.708f, 0.292f};
    md.displayPrimaryGreen       = {0.170f, 0.797f};
    md.displayPrimaryBlue        = {0.131f, 0.046f};
    md.whitePoint                = {0.3127f, 0.3290f};
    md.maxLuminance              = m_peakNits > 0.0f ? m_peakNits : 1000.0f;
    md.minLuminance              = m_minNits;
    md.maxContentLightLevel      = md.maxLuminance;
    md.maxFrameAverageLightLevel = m_paperWhiteNits;
    const VkSwapchainKHR swapchain = m_swapchain.GetSwapchain();
    setMetadata(m_device.GetDevice(), 1, &swapchain, &md);
}

} // namespace bhr
