#pragma once

// App/State/TimelinePlayer.h - the transport over a Timeline: playhead, play / loop,
// recording, and the telemetry of the last applied sample. The timeline (the keys) is not
// kept here; the player only says where in it the view is.

#include "App/Timeline.h"
#include "Utils/Math.h"

namespace bhr {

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

} // namespace bhr
