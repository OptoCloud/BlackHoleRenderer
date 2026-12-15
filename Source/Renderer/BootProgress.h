#pragma once

// Renderer/BootProgress.h - progress of the start-up pipeline builds.
//
// The first launch after a shader change has no usable pipeline cache, so the driver compiles
// every compute pipeline from scratch (the large float64 tracers take seconds each) while the
// window shows nothing. Every ComputePass reports here before it builds; the app registers a
// callback that draws a progress frame, but only on a cold start (shader files newer than the
// saved pipeline cache), so a warm start is not slowed by drawing.

#include <filesystem>
#include <functional>
#include <string>

namespace bhr::boot {

// One step about to start. before/share are fractions of the whole start-up (0..1): the work
// done before this step and this step's own share, from the hardcoded difficulty table in
// BootProgress.cpp (the big float64 tracers are most of the compile time).
struct Step
{
    std::string what;        // the shader about to be built
    int   done     = 0;      // steps built so far
    int   expected = 1;      // steps in a normal start-up
    float before   = 0.0f;
    float share    = 0.0f;
};
using Callback = std::function<void(const Step&)>;

// Decides whether this start is cold: the pipeline cache file is missing, or older than the
// newest .spv under shadersDir.
void Begin(const std::filesystem::path& cacheFile, const std::filesystem::path& shadersDir);
// Registers the drawing callback (only called on a cold start). Empty = none.
void SetCallback(Callback cb);
// A pipeline is about to be built.
void Notify(const std::string& what);
// Start-up is over: drop the callback.
void End();

bool IsCold();
int  Done();

// The weight of a step in the hardcoded table, and the total of a normal start-up.
double StepWeight(const std::string& what);
double TotalWeight();

} // namespace bhr::boot
