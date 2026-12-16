#pragma once

// App/State/VrGovernor.h - the VR frame-rate governor: picks the render scale and sample
// density of the next frame from the last frame's cost so the headset never drops below the
// minimum rate. StepGovernor is pure (no GPU, no clock, no environment), so it is unit-tested
// (Tests/TestVrGovernor.cpp); the application measures the cost and applies the eye size.

#include <cstdint>
#include <optional>

namespace bhr {

inline constexpr float kVrMinFps      = 24.0f;          // hard floor the governor defends
// Governor range. The budget is the fraction of a full-size eye's NEAR-HOLE rays
// (the ones that need the geodesic integrator) traced each frame. Rays that pass
// far from the hole are closed-form and effectively free, so the far sky is
// always drawn at every pixel; the budget only decides how the expensive region
// is paid for, through the sample density. The density floor is the user's (VR page,
// "Lowest ray density"): below it the frame rate gives way before the picture does
// (the headset's compositor reprojects between frames).
// Absolute limits of the sliders:
inline constexpr float kFloorResScale = 0.25f;
inline constexpr float kFloorDensity  = 1.0f / 12.0f;   // below this the fill-in leaves holes

struct VrGovernor
{
    float    targetFps = 45.0f;                  // governor aim (>= kVrMinFps)
    float    scale = 0.6f;                       // eye resolution scale, fixed by the user
    float    minDensity = 0.4f;                  // governor floor: near-hole ray density
    float    budget = 0.25f;                     // fraction of the full eye's pixels traced per frame
    float    resScale = 0.6f;                    // the scale in use (scale, clamped)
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
    long     framesBelowFloor = 0;               // frames slower than kVrMinFps (after warm-up)
    double   statsClock = 0.0;
};

// What the last frame cost, as the application measured it.
struct VrFrameCost
{
    float wallMs = 0.0f;                         // time since the previous frame
    bool  timed  = false;                        // the previous frame's GPU timestamps were read
    float gpuMs  = 0.0f;                         // their span (with g.cpuMs: the frame's critical path)
    std::optional<double> pinnedBudget;          // BHR_VR_BUDGET: the budget is pinned (governor off)
};

struct VrEyeSize { uint32_t width = 0, height = 0; };

// One governor step. Returns the eye size to trace next (even, at least 64, at most `eye`),
// The eye resolution never follows the load (g.scale, the user's setting): a changing size
// makes the picture swim and rebuilds size-dependent work such as the lens bloom kernel.
// or nothing when this frame says nothing about the cost (no time passed, or a lone stall):
// the caller then keeps the size it had.
[[nodiscard]] std::optional<VrEyeSize> StepGovernor(VrGovernor& g, const VrFrameCost& cost, VrEyeSize eye);

} // namespace bhr
