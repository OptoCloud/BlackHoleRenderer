#pragma once

// App/State/JobRunner.h - render jobs (a background still or sequence, from the GUI or
// headless): the running job, its GPU pacing, its offscreen size and how the run ends.

#include "App/RenderJob.h"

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
};

} // namespace bhr
