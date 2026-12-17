#pragma once

// App/VrState.h - the application's VR state: the per-eye tracers and images, the
// in-headset panel and the rig (ApplicationVR.cpp). The knobs are VrSettings
// (App/State/VrSettings.h), the frame-rate governor VrGovernor.

#include "PostProcessGpu/GpuPostChain.h"
#include "PostProcessGpu/LensKernelCache.h"
#include "Progressive/SparseRenderer.h"
#include "Renderer/DisplayPass.h"
#include "Renderer/Image.h"
#include "App/State/VrEye.h"
#include "App/State/VrGovernor.h"
#include "App/State/VrSettings.h"
#include "App/Ui/VrPointerFeed.h"
#include "VR/PanelPointer.h"

#include <array>
#include <cstdint>
#include <memory>

namespace bhr {

// What the compositor is handed. 8-bit sRGB is the one format every OpenVR
// Vulkan compositor path accepts; the blit into it applies the display encode,
// exactly as the desktop blit into the sRGB swapchain does.
inline constexpr VkFormat kEyeSubmitFormat = VK_FORMAT_R8G8B8A8_SRGB;

struct VrState
{
    VrSettings     set;                          // the knobs (VR page, settings file)
    SparseRenderer sparse[2];                    // one preview tracer per eye
    Image          eyeHdr[2];                    // RGBA16F, traced at the active (scaled) extent
    Image          eyeSubmit[2];                 // RGBA8 sRGB, full eye size, what the compositor gets
    std::unique_ptr<LensKernelCache> lensKernels;   // both eyes', one kernel per resolution level
    GpuPostChain   post[2];                      // per-frame GPU grade of each eye (m_postSettings)
    DisplayPass    display[2];                   // post off: exposure + Reinhard of each eye (as the desktop preview)
    uint32_t       frameCounter = 0;
    VkExtent2D     eyeExtent{};                  // full per-eye size (runtime recommendation)
    VkExtent2D     activeExtent{};               // traced this frame (<= eyeExtent)
    Image          panelImage;                   // the GUI as shown in the headset (swapchain format)
    VkExtent2D     panelExtent{};
    bool           panelDrawn = false;           // drawn this frame, hand it over after submit
    bool           panelWasMenu = false;
    DMat4          menuPose{1.0};                // tracking-from-panel, set when the menu opens
    bool           prevMenuBtn = false;
    bool           prevRecenterBtn = false;
    // The hand pointers (VR/PanelPointer.h): per hand state and this frame's output, which hand
    // is the mouse, and what ImGui was last told.
    std::array<vrpanel::HandState, 2>  hand;
    std::array<vrpanel::HandOutput, 2> handOut;
    vrpanel::Tuning                    pointerTuning;
    int                                mouseOwner = 1;
    ui::VrMouseState                   mouse;
    DMat4          recenterInv{1.0};             // tracking space -> rig space (yaw + position)
    bool           recentered = false;
};

} // namespace bhr
