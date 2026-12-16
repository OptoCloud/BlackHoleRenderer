#pragma once

// App/VrState.h - the application's VR state: the per-eye tracers and images, the
// in-headset panel, the rig, and the frame-rate governor (ApplicationVR.cpp).

#include "PostProcessGpu/GpuPostChain.h"
#include "Progressive/SparseRenderer.h"
#include "Renderer/DisplayPass.h"
#include "Renderer/Image.h"
#include "App/State/VrEye.h"
#include "App/State/VrGovernor.h"

#include <cstdint>

namespace bhr {

// What the compositor is handed. 8-bit sRGB is the one format every OpenVR
// Vulkan compositor path accepts; the blit into it applies the display encode,
// exactly as the desktop blit into the sRGB swapchain does.
inline constexpr VkFormat kEyeSubmitFormat = VK_FORMAT_R8G8B8A8_SRGB;

struct VrState
{
    SparseRenderer sparse[2];                    // one preview tracer per eye
    Image          eyeHdr[2];                    // RGBA16F, traced at the active (scaled) extent
    Image          eyeSubmit[2];                 // RGBA8 sRGB, full eye size, what the compositor gets
    GpuPostChain   post[2];                      // per-frame GPU grade of each eye (m_postSettings)
    DisplayPass    display[2];                   // post off: exposure + Reinhard of each eye (as the desktop preview)
    uint32_t       frameCounter = 0;
    VkExtent2D     eyeExtent{};                  // full per-eye size (runtime recommendation)
    VkExtent2D     activeExtent{};               // traced this frame (<= eyeExtent)
    Image          panelImage;                   // the GUI as shown in the headset (swapchain format)
    VkExtent2D     panelExtent{};
    bool           panelDrawn = false;           // drawn this frame, hand it over after submit
    bool           panelEnabled = true;          // show the GUI inside the headset
    bool           hudInHeadset = true;          // head-locked HUD while flying
    bool           panelWasMenu = false;
    DMat4          menuPose{1.0};                // tracking-from-panel, set when the menu opens
    float          panelWidthM = 1.6f;           // menu panel width in metres
    float          panelDistM = 1.7f;
    float          hudFovDeg = 90.0f;            // horizontal angle the head-locked HUD wraps around you
    float          turnRate = 70.0f;             // smooth turn, degrees per second at full stick
    bool           prevMenuBtn = false;
    bool           prevRecenterBtn = false;
    bool           prevTrigger = false;
    bool           laserOnPanel = false;
    DMat4          recenterInv{1.0};             // tracking space -> rig space (yaw + position)
    bool           recentered = false;
    float          worldScale = 1.0f;            // scene units (M) per real metre
    bool           mirrorBoth = true;            // desktop mirror: both eyes or left only
    bool           singlePrecision = true;       // float32 tracer (BHR_VR_FP64=1 selects the double one)
    float          weakFieldM = 12.0f;           // analytic far-field beyond this impact parameter (0 = off)
    int            maxSteps = 192;               // geodesic step cap in VR (latency of the slowest ray)
};

} // namespace bhr
