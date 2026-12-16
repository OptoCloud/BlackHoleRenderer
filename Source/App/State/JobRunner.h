#pragma once

// App/State/JobRunner.h - render jobs (a background still or sequence, from the GUI or
// headless): the running job, its GPU pacing, its offscreen size and how the run ends.

#include "App/State/RenderJob.h"

#include <algorithm>
#include <string>

namespace bhr {

struct JobRunner
{
    RenderJob       job;
    std::string     status;
    double          dutyCycle        = 0.8;    // GPU share during jobs
    double          liveBudgetMs     = 50.0;   // per-frame trace budget, live tile view
    double          jobBudgetMs      = 150.0;  // background job (desktop stays usable)
    double          headlessBudgetMs = 400.0;  // headless (nothing else to keep smooth)
    // Offscreen render size for GUI-started jobs (0 = the window size).
    int             renderW = 0, renderH = 0;
    bool            sizeApplied = false;
    double          lastReadbackMs = 0.0;      // last WriteCaptureExr: GPU readback, then EXR write
    double          lastSaveMs     = 0.0;
    HeadlessRequest headless;                  // chosen before Run()
    int             exitCode = 0;              // 0 ok, 2 failed

    [[nodiscard]] bool Active() const { return job.kind != RenderJob::Kind::None; }
    // The per-submission trace budget: a headless job, a job, or the live tile view.
    [[nodiscard]] double TraceBudgetMs() const
    {
        return Active() ? (job.headless ? headlessBudgetMs : jobBudgetMs) : liveBudgetMs;
    }
};

// The GPU duty cycle of a job, as a token bucket on MEASURED GPU time: the job may not have
// kept the GPU busy for more than `duty` of the wall time since it started. Measurements
// arrive a few frames late, so the frame just submitted is counted at the measured per-frame
// average (the scheduler's prediction is deliberately pessimistic, right for the watchdog,
// wrong for pacing). The average duty is exact; the lag only shifts when the idle time is
// taken. Returns the idle time to take now, ms (at most 2 s; <= 0.5 means none).
[[nodiscard]] inline double JobThrottleSleepMs(double duty, double measuredMs, double predictedMs, double gpuMsSinceStart,
                                               double elapsedMs)
{
    const double d = std::clamp(duty, 0.05, 1.0);
    if (d >= 0.999)
        return 0.0;
    const double inFlight = measuredMs > 0.0 ? std::min(measuredMs, std::max(predictedMs, 0.0)) : predictedMs;
    const double busyMs   = gpuMsSinceStart + std::max(inFlight, 0.0);
    return std::min(busyMs / d - elapsedMs, 2000.0);
}

} // namespace bhr
