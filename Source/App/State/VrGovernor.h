#pragma once

// App/State/VrGovernor.h - the VR frame-rate governor: picks the resolution level and the
// sample density of the next frame from the last frames' cost so the headset never drops below
// the minimum rate. StepGovernor is pure (no GPU, no clock, no environment), so it is unit-tested
// (Tests/TestVrGovernor.cpp); the application measures the cost and applies the eye size.

#include <array>
#include <cstdint>
#include <optional>

namespace bhr {

inline constexpr float kVrMinFps      = 24.0f;          // hard floor the governor defends
// The eye resolution moves only between these levels (fraction of the full eye size, per axis):
// every size-dependent thing (the lens bloom kernel above all) can be built once per level.
inline constexpr std::array<float, 3> kVrLevels{0.6f, 0.8f, 1.0f};
inline constexpr int kVrTopLevel = static_cast<int>(kVrLevels.size()) - 1;
// Level hysteresis. Down: still late with the near-hole density already spent down to this
// (or to the user's floor, if higher) for kVrDownHeldS. Up: (nearly) every ray traced and the
// whole cost scaled by the next level's area still fits, for kVrUpHeldS. Switches are at least
// kVrLevelHoldS apart (a frame rate below the floor does not wait for that), and an up that is
// taken back within kVrFlapS doubles the wait before the next try, up to kVrUpHeldMaxS.
inline constexpr float kVrDownDensity = 0.5f;
inline constexpr float kVrUpDensity   = 0.95f;
inline constexpr float kVrDownHeldS   = 1.0f;
inline constexpr float kVrFloorHeldS  = 0.5f;
inline constexpr float kVrUpHeldS     = 4.0f;
inline constexpr float kVrLevelHoldS  = 4.0f;
inline constexpr float kVrFlapS       = 15.0f;
inline constexpr float kVrUpHeldMaxS  = 60.0f;

// Governor range. The budget is the fraction of a full-size eye's NEAR-HOLE rays
// (the ones that need the geodesic integrator) traced each frame. Rays that pass
// far from the hole are closed-form and effectively free, so the far sky is
// always drawn at every pixel; the budget only decides how the expensive region
// is paid for, through the sample density. The density floor is the user's (VR page,
// "Lowest ray density"): below it the frame rate gives way before the picture does
// (the headset's compositor reprojects between frames).
// Absolute limit of the slider:
inline constexpr float kFloorDensity  = 1.0f / 12.0f;   // below this the fill-in leaves holes

struct VrGovernor
{
    float    targetFps = 45.0f;                  // governor aim (>= kVrMinFps), in effect this run
    float    chosenFps = 0.0f;                   // the user's slider choice (saved); 0 = derive (VrTargetFps)
    int      pinnedLevel = 0;                    // user: 0 = automatic, 1..3 = hold that level
    int      level = 0;                          // index into kVrLevels in use
    float    upHeldS = 0.0f;                     // how long the step-up condition has held
    float    downHeldS = 0.0f;                   // ... and the step-down one
    float    sinceSwitchS = kVrLevelHoldS;       // time since the last level switch
    bool     lastSwitchUp = false;
    float    upNeededS = kVrUpHeldS;             // grows when stepping up did not last
    float    minDensity = 0.4f;                  // governor floor: near-hole ray density
    float    budget = 0.25f;                     // fraction of the full eye's pixels traced per frame
    float    resScale = kVrLevels[0];            // the scale of the level in use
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

// The governor's aim: the user's choice when there is one (chosenFps > 0, at least
// kVrMinFps), else half the headset's refresh rate, at least 30 (45 without a rate).
[[nodiscard]] float VrTargetFps(float chosenFps, float displayHz);

// The size traced at a level: even, at least 64, at most the full eye.
[[nodiscard]] VrEyeSize VrLevelSize(int level, VrEyeSize eye);

// One governor step. Returns the eye size to trace next (the size of g.level, VrLevelSize),
// or nothing when this frame says nothing about the cost (no time passed, or a lone stall):
// the caller then keeps the size it had.
[[nodiscard]] std::optional<VrEyeSize> StepGovernor(VrGovernor& g, const VrFrameCost& cost, VrEyeSize eye);

} // namespace bhr
