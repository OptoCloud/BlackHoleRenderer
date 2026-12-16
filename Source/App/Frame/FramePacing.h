#pragma once

// App/Frame/FramePacing.h - the desktop frame's pacing: the render lock on the window's
// resizability, the live frame limit, and a job's GPU duty cycle.

namespace bhr {

class  Window;
class  TileRenderer;
struct JobRunner;
struct WindowPacing;

// The window cannot be resized while the render is locked.
void ApplyRenderLock(WindowPacing& pacing, Window& window, bool locked);
// Sleeps out the rest of the frame at pacing.fpsCap; uncapped (a job, a headset) only notes
// the frame's end.
void LimitFrameRate(WindowPacing& pacing, bool uncapped);
// During a job, leaves the GPU idle for part of every frame (JobRunner::dutyCycle).
void ThrottleGpu(const JobRunner& jobs, const TileRenderer& tile);

} // namespace bhr
