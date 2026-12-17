// The desktop frame's pacing: render lock, frame limit, job duty cycle (App/Frame/FramePacing.h).

#include "App/Frame/FramePacing.h"
#include "App/State/JobRunner.h"
#include "App/State/WindowPacing.h"
#include "Trace/TileRenderer.h"
#include "Platform/Window.h"

#include <chrono>
#include <cstdint>
#include <thread>

#include <GLFW/glfw3.h>

namespace bhr {

// Render lock: the window cannot be resized while the render is locked.
void ApplyRenderLock(WindowPacing& pacing, Window& window, bool locked)
{
    if (locked != pacing.lockApplied)
    {
        glfwSetWindowAttrib(window.GetHandle(), GLFW_RESIZABLE, locked ? GLFW_FALSE : GLFW_TRUE);
        pacing.lockApplied = locked;
    }
}

void LimitFrameRate(WindowPacing& pacing, bool uncapped, double farSkyMs)
{
    const double seconds = FramePeriod(pacing, uncapped, farSkyMs);
    if (seconds <= 0.0)
    {
        pacing.lastFrameEnd = std::chrono::steady_clock::now();
        return;
    }
    using clock = std::chrono::steady_clock;
    const auto period = std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(seconds));
    const auto target = pacing.lastFrameEnd + period;
    auto now = clock::now();
    if (now < target)
    {
        // Sleep most of the wait, then yield for the last millisecond (sleep granularity).
        if (target - now > std::chrono::milliseconds(2))
            std::this_thread::sleep_for(target - now - std::chrono::milliseconds(1));
        while (clock::now() < target)
            std::this_thread::yield();
        now = target;
    }
    pacing.lastFrameEnd = now;     // not target + period: after a stall, do not run a burst to catch up
}

// GPU duty cycle: Windows has no hard GPU share cap, so a job leaves the GPU idle for part of
// every frame: the loop period is stretched to gpuMs / duty (JobThrottleSleepMs).
void ThrottleGpu(const JobRunner& jobs, const TileRenderer& tile)
{
    if (!jobs.Active())
        return;
    const double elapsedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - jobs.job.start).count();
    const double sleepMs = JobThrottleSleepMs(jobs.dutyCycle, tile.GetTraceMsPerFrame(), tile.GetPredictedMsLastFrame(),
                                              tile.GetGpuMsTotal() - jobs.job.gpuMsBase, elapsedMs);
    if (sleepMs > 0.5)
        std::this_thread::sleep_for(std::chrono::microseconds(static_cast<int64_t>(sleepMs * 1000.0)));
}

} // namespace bhr
