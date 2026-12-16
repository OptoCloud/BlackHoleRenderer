#pragma once

// App/State/TimelinePlayer.h - the transport over a Timeline: playhead, play / loop,
// recording, and the telemetry of the last applied sample. The timeline (the keys) is not
// kept here; the player only says where in it the view is.

#include "App/Timeline.h"
#include "Utils/Math.h"

namespace bhr {

class Camera;

struct TimelinePlayer
{
    // The last applied sample: its telemetry holds while the camera is still at its position.
    bool              sampleHasTelemetry = false;
    TimelineTelemetry sampleTelemetry;
    DVec3             samplePos{0.0};
    double            sampleTime     = 0.0;

    double            playhead       = 0.0;
    double            keySpacing     = 2.0;   // "Append key": seconds after the last key
    bool              playing        = false;
    bool              loop           = false;

    // Record: a key every recordInterval seconds while the camera flies.
    bool              recording      = false;
    double            recordInterval = 0.25;
    double            recordStart    = 0.0;
    double            recordOffset   = 0.0;
    double            recordLastKey  = -1e9;
};

// Play / pause; from the end it starts over.
void TogglePlay(TimelinePlayer& p, double duration);
// Stop at 0 / pause at t. The caller shows the sample there (ApplySample).
void StopAt0(TimelinePlayer& p);
void Seek(TimelinePlayer& p, double t);

// One frame of the transport. While recording the playhead follows the wall clock (`now`)
// and addKey asks for a key at t every recordInterval; while playing it advances by dt,
// wraps (loop) or stops at the end, and apply asks for the sample at t.
struct PlayerStep
{
    bool   addKey = false;
    bool   apply  = false;
    double t      = 0.0;
};
[[nodiscard]] PlayerStep Advance(TimelinePlayer& p, const Timeline& tl, double dt, double now);

// Poses `camera` at the timeline's sample t and, when the timeline animates them, sets
// `params` (the traced body's parameters, passed in by the caller); remembers the sample's
// telemetry and where the camera was put.
void ApplySample(TimelinePlayer& p, const Timeline& tl, double t, Camera& camera, BlackHoleParams& params);

// The last sample's telemetry while the camera is still at its position, else nullptr.
[[nodiscard]] const TimelineTelemetry* SampleTelemetryAt(const TimelinePlayer& p, const Timeline& tl, const DVec3& cameraPos);

} // namespace bhr
