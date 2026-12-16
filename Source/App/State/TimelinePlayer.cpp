#include "App/State/TimelinePlayer.h"

#include "Scene/Camera.h"

#include <algorithm>
#include <cmath>

namespace bhr {

void TogglePlay(TimelinePlayer& p, double duration)
{
    if (!p.playing && p.playhead >= duration) p.playhead = 0.0;
    p.playing = !p.playing;
}

void StopAt0(TimelinePlayer& p)
{
    p.playing  = false;
    p.playhead = 0.0;
}

void Seek(TimelinePlayer& p, double t)
{
    p.playhead = t;
    p.playing  = false;
}

PlayerStep Advance(TimelinePlayer& p, const Timeline& tl, double dt, double now)
{
    PlayerStep step;
    if (p.recording)
    {
        const double t = p.recordOffset + (now - p.recordStart);
        if (t - p.recordLastKey >= p.recordInterval)
        {
            step.addKey     = true;
            step.t          = t;
            p.recordLastKey = t;
        }
        p.playhead = t;
        return step;
    }
    if (!p.playing || tl.Empty())
        return step;
    p.playhead += dt;
    const double dur = tl.Duration();
    if (p.playhead > dur)
    {
        if (p.loop && dur > 0.0) p.playhead = std::fmod(p.playhead, dur);
        else { p.playhead = dur; p.playing = false; }
    }
    step.apply = true;
    step.t     = p.playhead;
    return step;
}

void ApplySample(TimelinePlayer& p, const Timeline& tl, double t, Camera& camera, BlackHoleParams& params)
{
    if (tl.Empty())
        return;
    const TimelineSample s = tl.Evaluate(t, params);
    camera.SetLook(s.pos, s.yaw, s.pitch, s.roll);
    camera.SetFovY(s.fovY);
    if (tl.animateParams)
        params = s.params;
    p.sampleHasTelemetry = s.hasTelemetry;
    p.sampleTelemetry    = s.telemetry;
    p.samplePos          = camera.GetWorldPosition();
    p.sampleTime         = t;
}

const TimelineTelemetry* SampleTelemetryAt(const TimelinePlayer& p, const Timeline& tl, const DVec3& cameraPos)
{
    if (!p.sampleHasTelemetry || tl.Empty())
        return nullptr;
    const double tol = 1e-9 * std::max(1.0, glm::length(p.samplePos));
    return glm::length(cameraPos - p.samplePos) <= tol ? &p.sampleTelemetry : nullptr;
}

} // namespace bhr
