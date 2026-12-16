#pragma once

// App/VrState.h - the application's VR state: the per-eye tracers and images, the
// in-headset panel, the rig, and the frame-rate governor (ApplicationVR.cpp).

#include "PostProcessGpu/GpuPostChain.h"
#include "Progressive/SparseRenderer.h"
#include "Renderer/DisplayPass.h"
#include "Renderer/Image.h"

#include <cstdint>

namespace bhr {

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

// Picks the render scale and sample density of the next frame from the last frame's cost
// so the headset never drops below the minimum rate (Application::kVRMinFps).
struct VrGovernor
{
    float    targetFps = 45.0f;                  // governor aim (>= kVRMinFps)
    float    minScale = 0.6f;                    // governor floor: eye resolution scale
    float    minDensity = 0.4f;                  // governor floor: near-hole ray density
    float    budget = 0.25f;                     // fraction of the full eye's pixels traced per frame
    float    resScale = 0.5f;                    // per-axis render scale derived from the budget
    float    density = 1.0f;                     // sample density derived from the budget
    float    frameMs = 0.0f;                     // smoothed frame cost the governor steers by (GPU + CPU, or wall time)
    float    wallMs = 0.0f;                      // smoothed wall time between frames (the frame rate shown)
    float    cpuMs = 0.0f;                       // last frame: CPU time from the queue-idle wait to the submit
    float    gpuMs = 0.0f;                       // last frame: GPU time of its command buffer (timestamps)
    bool     costTimed = false;                  // the last governor step used GPU + CPU cost (not wall time)
    bool     lastSubmitted = false;              // the previous frame was recorded and submitted
    uint32_t lastSlot = 0;                       // its frame slot (for its timestamps)
    float    worstMs = 0.0f;                     // worst frame in the current stats window
    int      hitchFrames = 0;
    float    ceiling = 1.0f;                     // budget at the last overrun (relaxes slowly)
    int      overruns = 0;                       // consecutive frames slower than the target
    long     framesBelowFloor = 0;               // frames slower than kVRMinFps (after warm-up)
    double   statsClock = 0.0;
};

} // namespace bhr
