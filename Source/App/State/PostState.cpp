#include "App/State/PostState.h"

#include "App/Timeline.h"
#include "BlackHole/BlackHoleParams.h"
#include "View/Camera.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace bhr {

void EnsurePostTrack(PostState& s, const Timeline& tl, const BlackHoleParams& params)
{
    uint64_t key = 1469598103934665603ull;
    auto mix = [&](double v) { uint64_t b; std::memcpy(&b, &v, 8); key = (key ^ b) * 1099511628211ull; };
    mix(tl.fps);
    mix(static_cast<double>(tl.keys.size()));
    const post::PostDriverMapping& m = s.settings.driverMapping;
    for (double v : {m.fluxLo, m.fluxHi, m.tidalLo, m.tidalHi, m.tempLo, m.tempHi, m.gloadLo, m.gloadHi}) mix(v);
    for (const TimelineKey& k : tl.keys)
    {
        mix(k.t); mix(k.pos.x); mix(k.yaw); mix(k.pitch); mix(k.roll);
        mix(k.hasTelemetry ? k.telemetry.tidal_g + 3.0 * k.telemetry.radiationFlux_Wm2 + 7.0 * k.telemetry.temperatureK : -1.0);
    }
    if (key == s.trackKey) return;
    s.trackKey = key;
    s.track.fps = tl.fps > 0.0 ? tl.fps : 30.0;
    s.track.frames.clear();
    Camera cam;   // SetLook alone decides the view (the basis does not depend on the rest)
    const int n = tl.FrameCount();
    for (int i = 0; i < n; ++i)
    {
        const TimelineSample smp = tl.Evaluate(static_cast<double>(i) / s.track.fps, params);
        post::PostTelemetry t;
        if (smp.hasTelemetry)
        {
            const TimelineTelemetry& tm = smp.telemetry;
            t.flux_Wm2 = tm.radiationFlux_Wm2; t.tidal_g = tm.tidal_g; t.temperatureK = tm.temperatureK;
            t.properAccel_g = tm.properAccel_g; t.speedLocal = tm.speedLocal; t.thrust = tm.thrust;
            t.hasAxis = glm::length(tm.tidalAxis) > 0.0;   // as the EXR header (TelemetryToJson)
            for (int c = 0; c < 3; ++c) t.tidalAxis[c] = tm.tidalAxis[c];
            cam.SetLook(smp.pos, smp.yaw, smp.pitch, smp.roll);
            const DMat4 invV = glm::inverse(cam.GetViewMatrix());
            for (int c = 0; c < 3; ++c) { t.right[c] = invV[0][c]; t.up[c] = invV[1][c]; }
            t.hasBasis = true;
        }
        s.track.frames.push_back(post::PostSampleFromTelemetry(t, s.settings.driverMapping));
    }
}

bool ResolvePost(PostState& s, bool fromTimeline, double sampleTime, uint32_t frameNo)
{
    if (fromTimeline)
    {
        const double f = std::max(0.0, std::round(sampleTime * s.track.fps));
        s.frameIn = post::PostFrameInSequence(s.track, s.settings, static_cast<uint32_t>(f));
    }
    else
        s.frameIn = post::PostFrameAlone(s.manualDrivers, s.settings, frameNo);
    const post::PostProcessSettings r = post::ResolvePostFrame(s.settings, s.frameIn);
    // frameIndex animates grain and the failures; the chains set it per frame themselves.
    post::PostProcessSettings a = r, b = s.resolved;
    a.frameIndex = b.frameIndex = 0;
    const bool changed = !(a == b);
    if (changed)
        s.dirty = true;
    s.resolved = r;
    return changed;
}

bool GradeReadback(PostState& s, std::span<const uint16_t> linear, uint32_t frameIndex)
{
    const size_t halves = static_cast<size_t>(s.cpu.Width()) * s.cpu.Height() * 4;
    if (halves == 0 || linear.size() != halves)
        return false;
    std::memcpy(s.cpu.InputBuffer(), linear.data(), halves * sizeof(uint16_t));
    s.resolved.frameIndex = frameIndex;
    s.cpu.Grade(s.resolved);
    s.dirty = false;
    return true;
}

} // namespace bhr
