#pragma once

// App/ExportMetadata.h - the observer, ship, forces and time blocks of the metadata saved in
// every EXR (docs/Image-Export.md "Metadata"). The JSON goes into the file's "comments"
// attribute with the rest of CaptureMetadata (App/Capture.h), and every value also becomes a
// typed header attribute (exr::AttributesFromJson). CPU only, unit-tested in
// Tests/TestExportMetadata.cpp.
//
// Units: lengths in scene units (G M / c^2 for mass 1; the hole has mass blackHole.mass),
// speeds in c, accelerations in c^2 per scene unit, times in seconds of the timeline clock or
// in scene units of proper time for the ship.

#include "Utils/Math.h"

#include <nlohmann/json_fwd.hpp>

namespace bhr {

class  Camera;
class  FlightModel;
struct BlackHoleParams;
struct TimelineTelemetry;

// The proper acceleration a hovering observer (fixed r and latitude, co-rotating with the
// frame dragging: the Boyer-Lindquist ZAMO) needs at `rel` to stay put: the gradient of the
// log lapse, a_mu = d_mu ln alpha, alpha^2 = Delta Sigma / A. This is what "gravity" feels
// like to a ship holding its position; a ship in free fall feels none of it.
struct HoverGravity
{
    bool   valid = false;       // false inside the horizon (nothing can hover there)
    double magnitude = 0.0;     // |a|, c^2 per scene unit
    DVec3  direction{0.0};      // unit, world axes: the way the thrust must push (away from the hole)
};
[[nodiscard]] HoverGravity HoverAcceleration(const DVec3& rel, double M, double a);

// The camera observer the renderer traces from (TetradKS.hlsl CameraObserverKS: slice-normal,
// hovering by cameraHover, then blended toward the supplied 4-velocity), as u^mu in
// Kerr-Schild coordinates relative to the hole.
[[nodiscard]] DVec4 CameraObserver(const DVec3& rel, const BlackHoleParams& p);

// The "observer", "ship", "forces" and "time" blocks. flight: the piloted ship, or null when
// flight mode is off; tm: the timeline sample's telemetry, or null.
[[nodiscard]] nlohmann::json ObserverMetadata(const Camera& camera, const BlackHoleParams& p,
                                              const FlightModel* flight, const TimelineTelemetry* tm,
                                              double timelineTime);

} // namespace bhr
