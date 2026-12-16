// The frame's picture into the swapchain: every path goes through a display pass
// (Renderer/DisplayPass, Composite/PreviewDisplay.hlsl), whose output dither replaces the
// undithered 8-bit rounding of the blit into the sRGB swapchain. The images the passes read
// (the storage image, the post chains' outputs) stay undithered for the EXR captures.

#include "Application.h"
#include "PostProcessCore/OutputDither.h"

#include <imgui.h>

#include <cstdint>
#include <optional>

namespace bhr {

namespace {

// BHR_DITHER, read once: it wins over the setting for the whole run.
const std::optional<float>& EnvDither()
{
    static const std::optional<float> env = post::EnvDitherStrength();
    return env;
}

} // namespace

float Application::DitherStrength() const
{
    return EnvDither().value_or(m_live.ditherStrength);
}

void Application::PresentView(RenderMode effective, bool pictureChanged)
{
    // A new noise pattern only with a new picture: a held preview or a finished render keeps
    // its grain still instead of crawling.
    if (pictureChanged)
        ++m_live.ditherFrame;
    DisplayParams params{.transform      = DisplayTransform::ExposureReinhard,
                         .exposureEV     = m_tile.GetExposureEV(),
                         .ditherStrength = DitherStrength(),
                         .ditherSeed     = m_live.ditherFrame};

    // A graded view lives in its post chain's own image (display-referred already).
    if (const GpuPostChain* post = m_live.shownPost; post != nullptr && m_live.postPresent.Ready())
    {
        params.transform = DisplayTransform::Passthrough;
        const VkExtent2D ext = m_renderer.GetRenderExtent();
        m_live.postPresent.Record(m_renderer.GetCurrentCmd(), ext, params, post == &m_live.fullPost ? 1 : 0);
        m_renderer.BlitImagesToSwapchain({{m_live.postPresent.GetImage(), {0, 0},
                                           {static_cast<int32_t>(ext.width), static_cast<int32_t>(ext.height)}, 0.0f, 1.0f}});
        return;
    }
    // Full: the composite (or a CPU grade) is tone mapped already. Preview and sky-only
    // frames are linear HDR: the full render's exposure and Reinhard curve (no bloom), out
    // of place, so the held image stays linear.
    if (effective == RenderMode::Full)
        params.transform = DisplayTransform::Passthrough;
    m_renderer.PresentStorageImage(params);
}

bool Application::DitherSlider()
{
    ImGui::BeginDisabled(EnvDither().has_value());
    const bool changed = ImGui::SliderFloat("Dither", &m_live.ditherStrength, 0.0f, post::kDitherStrengthMax,
                                            m_live.ditherStrength > 0.0f ? "%.2f LSB" : "off");
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", EnvDither() ? "Set by BHR_DITHER for this run."
                                            : "Noise of this many 8-bit steps added before the picture is rounded for the screen\n"
                                              "(and the VR eyes), so dark gradients do not band. 1 is the standard amount; 0 is off.\n"
                                              "Saved EXR files and screenshots are never dithered.");
    return changed;
}

} // namespace bhr
