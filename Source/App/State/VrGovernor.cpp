// The VR frame-rate governor (App/State/VrGovernor.h).

#include "App/State/VrGovernor.h"
#include "Utils/Math.h"

#include <algorithm>
#include <cmath>

namespace bhr {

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

    const float kMinResScale = std::clamp(g.minScale, kFloorResScale, 1.0f);
    const float kMinDensity  = std::clamp(g.minDensity, kFloorDensity, 1.0f);
    const float kMinBudget   = kMinResScale * kMinResScale * kMinDensity;
    g.budget = std::clamp(g.budget, kMinBudget, 1.0f);
    // A pinned budget (BHR_VR_BUDGET) holds, clamped to the floors.
    if (cost.pinnedBudget)
        g.budget = static_cast<float>(std::clamp(*cost.pinnedBudget, static_cast<double>(kMinBudget), 1.0));

    // Spend the budget on resolution and density together (scale^2 * density).
    g.resScale = std::clamp(std::pow(g.budget, 0.25f), kMinResScale, 1.0f);
    g.density  = std::clamp(g.budget / (g.resScale * g.resScale), kMinDensity, 1.0f);

    // Even dimensions, never below a usable minimum.
    auto scaled = [&](uint32_t full) {
        const auto v = static_cast<uint32_t>(static_cast<float>(full) * g.resScale + 0.5f) & ~1u;
        return std::clamp(v, 64u, full);
    };
    return VrEyeSize{scaled(eye.width), scaled(eye.height)};
}

} // namespace bhr
