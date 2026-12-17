// The VR frame-rate governor (App/State/VrGovernor.h).

#include "App/State/VrGovernor.h"
#include "Utils/Math.h"

#include <algorithm>
#include <cmath>

namespace bhr {

// --------------------------------------------------------------------------
// Frame-rate governor.
//
// Two controls. The fine one is the ray density, moved every frame:
// The frame loop is synchronous in VR (one frame in flight, see RenderVRFrame),
// so a frame's cost is measured on the very next frame (GPU timestamps plus the
// CPU recording time; the wall time between frames when there are no timestamps)
// and responds to a budget change at once. A multiplicative controller on the
// traced-ray budget is enough:
//   - slower than the 24 fps floor   -> cut hard, at once
//   - slower than the target (twice) -> scale down in proportion
//   - comfortably faster             -> creep back up (3% a frame)
//   - on target                      -> probe upward slowly, below a ceiling
//
// The last rule exists because of how a headset compositor paces the app: when a
// frame does not fit one refresh, SteamVR locks the app to an integer fraction of
// the display rate (45 fps on a 90 Hz headset). Frame time then reads exactly
// "on target" however much of the interval the GPU actually used, so "raise only
// when faster than the target" never fires and every stray slow frame ratchets
// quality down for good. Probing upward finds the real limit; the ceiling (the
// budget at the last overrun, relaxing slowly) keeps the probe from hammering
// that limit every second.
//
// The coarse one is the resolution level (kVrLevels), moved rarely: only when the density
// has no more room and the condition has lasted (see the constants in the header).
// --------------------------------------------------------------------------
namespace {

// Level switching (pinned levels apply at once). dtS: this frame's time.
void StepLevel(VrGovernor& g, float dtS, float targetMs, float floorMs, float minDensity, bool budgetPinned)
{
    auto switchTo = [&](int level) {
        const bool up = level > g.level;
        if (g.lastSwitchUp && !up && g.sinceSwitchS < kVrFlapS)
            g.upNeededS = std::min(g.upNeededS * 2.0f, kVrUpHeldMaxS);
        // The rays traced stay the same (the budget); the controller takes it from there,
        // with a fresh cost average: the old one was measured at the other size.
        const float area = kVrLevels[level] * kVrLevels[level];
        g.budget = std::clamp(g.budget, area * minDensity, area);
        g.ceiling = g.budget;
        g.frameMs = 0.0f;
        g.overruns = 0;
        g.level = level;
        g.lastSwitchUp = up;
        g.sinceSwitchS = g.upHeldS = g.downHeldS = 0.0f;
    };

    g.level = std::clamp(g.level, 0, kVrTopLevel);
    if (g.pinnedLevel > 0)
    {
        const int want = std::min(g.pinnedLevel - 1, kVrTopLevel);
        if (want != g.level)
            switchTo(want);
        g.lastSwitchUp = false;
        g.upNeededS = kVrUpHeldS;
        g.upHeldS = g.downHeldS = 0.0f;
        return;
    }
    g.sinceSwitchS += dtS;
    if (g.sinceSwitchS > kVrUpHeldMaxS)
        g.upNeededS = kVrUpHeldS;
    if (budgetPinned)
        return;

    const float scale   = kVrLevels[g.level];
    const float density = g.budget / (scale * scale);
    const bool  spent   = density <= std::max(minDensity, kVrDownDensity) * 1.02f;
    const bool  late    = g.frameMs > targetMs * 1.08f;
    g.downHeldS = (late && spent) ? g.downHeldS + dtS : 0.0f;

    bool fits = false;
    if (g.level < kVrTopLevel && g.frameMs > 0.0f && density >= kVrUpDensity)
    {
        const float grow = kVrLevels[g.level + 1] / scale;
        fits = g.frameMs * grow * grow < targetMs * 1.05f;
    }
    g.upHeldS = fits ? g.upHeldS + dtS : 0.0f;

    const bool belowFloor = g.frameMs > floorMs;
    if (g.level > 0 && g.downHeldS >= (belowFloor ? kVrFloorHeldS : kVrDownHeldS)
        && (belowFloor || g.sinceSwitchS >= kVrLevelHoldS))
        switchTo(g.level - 1);
    else if (g.upHeldS >= g.upNeededS && g.sinceSwitchS >= kVrLevelHoldS)
        switchTo(g.level + 1);
}

} // namespace

float VrTargetFps(float chosenFps, float displayHz)
{
    if (chosenFps > 0.0f)
        return std::max(chosenFps, kVrMinFps);
    return displayHz > 0.0f ? std::max(30.0f, displayHz * 0.5f) : 45.0f;
}

VrEyeSize VrLevelSize(int level, VrEyeSize eye)
{
    const float scale = kVrLevels[std::clamp(level, 0, kVrTopLevel)];
    auto scaled = [scale](uint32_t full) {
        const auto v = static_cast<uint32_t>(static_cast<float>(full) * scale + 0.5f) & ~1u;
        return std::clamp(v, std::min(64u, full), full);
    };
    return {scaled(eye.width), scaled(eye.height)};
}

std::optional<VrEyeSize> StepGovernor(VrGovernor& g, const VrFrameCost& cost, VrEyeSize eye)
{
    const float wallMs = cost.wallMs;
    if (wallMs <= 0.0f)
        return std::nullopt;
    g.wallMs = (g.wallMs <= 0.0f) ? wallMs : glm::mix(g.wallMs, wallMs, 0.15f);

    // What the frame cost, rather than how far apart the compositor let the frames be: the
    // wall time is quantised to display refreshes (a frame that fits reads exactly one
    // interval, one that just misses reads two), the GPU timestamps of the previous frame plus
    // the CPU time spent recording it are not. The frame loop is serial (the queue-idle wait
    // in RenderVRFrame), so their sum is the frame's critical path, and the previous frame's
    // timestamps are complete here. Without timestamps (none recorded, not available) the
    // wall time is used as before.
    const float gpuMs = cost.gpuMs;
    g.costTimed = cost.timed;
    g.gpuMs = g.costTimed ? gpuMs : 0.0f;
    const float dtMs = g.costTimed ? gpuMs + g.cpuMs : wallMs;
    // The measured cost leaves out the compositor's own GPU work (distortion, reprojection)
    // and the CPU outside the measured span; it aims a tenth below the frame interval.
    // Wall time already contains both.
    constexpr float kCostAim = 0.9f;
    const float aim = g.costTimed ? kCostAim : 1.0f;

    // A lone stall (file dialog, window drag, shader compile) says nothing about
    // render cost; only react if it persists.
    if (dtMs > 250.0f && ++g.hitchFrames < 3)
        return std::nullopt;
    if (dtMs <= 250.0f)
        g.hitchFrames = 0;

    g.frameMs = (g.frameMs <= 0.0f) ? dtMs : glm::mix(g.frameMs, dtMs, 0.15f);
    g.worstMs = std::max(g.worstMs, dtMs);

    const float targetFps = std::max(g.targetFps, kVrMinFps);
    const float targetMs  = aim * 1000.0f / targetFps;
    const float floorMs   = aim * 1000.0f / kVrMinFps;

    if (dtMs > targetMs * 1.08f)
    {
        ++g.overruns;
        float cut = 1.0f;
        if (dtMs > floorMs)
        {
            cut = (g.overruns >= 2) ? 0.5f : 0.7f;    // the floor is defended immediately
            ++g.framesBelowFloor;
        }
        else if (g.overruns >= 2)                     // one late frame is noise; two is load
            cut = std::clamp(std::pow(targetMs / dtMs, 0.75f), 0.6f, 1.0f);
        if (cut < 1.0f)
        {
            g.budget *= cut;
            g.ceiling = g.budget;
        }
    }
    else
    {
        g.overruns = 0;
        g.ceiling  = std::min(g.ceiling * 1.0015f, 1.0f);
        if (dtMs < targetMs * 0.88f && g.frameMs < targetMs * 0.88f)
        {
            g.budget *= 1.03f;                        // clear headroom
            g.ceiling = std::max(g.ceiling, g.budget);
        }
        else if (g.budget < g.ceiling)
            g.budget = std::min(g.budget * 1.01f, g.ceiling);   // on target: probe
    }

    const float kMinDensity = std::clamp(g.minDensity, kFloorDensity, 1.0f);
    StepLevel(g, std::min(wallMs, 100.0f) * 0.001f, targetMs, floorMs, kMinDensity, cost.pinnedBudget.has_value());
    g.resScale = kVrLevels[g.level];
    const float area        = g.resScale * g.resScale;
    // The density is all there is to spend: the budget runs from its floor to every ray of
    // the eye at this size, so it never grows past what it can use.
    g.budget = std::clamp(g.budget, area * kMinDensity, area);
    // A pinned budget (BHR_VR_BUDGET) holds, clamped to the same range.
    if (cost.pinnedBudget)
        g.budget = static_cast<float>(std::clamp(*cost.pinnedBudget, static_cast<double>(area * kMinDensity),
                                                 static_cast<double>(area)));
    g.density = std::clamp(g.budget / area, kMinDensity, 1.0f);

    return VrLevelSize(g.level, eye);
}

} // namespace bhr
