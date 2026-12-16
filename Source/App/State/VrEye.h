#pragma once

// App/State/VrEye.h - one headset eye's camera: the rig is the scene camera, the head moves
// in it (tracking space, recentred and scaled to scene units), the eye sits on the head, and
// the frustum is the headset's off-axis one. Pure, so it is unit-tested (Tests/TestVrEye.cpp).

#include "Scene/CameraData.h"
#include "Utils/Math.h"

#include <cstdint>

namespace bhr {

class Camera;

// What the headset reports for one eye this frame, and the rig settings it is read with.
struct VrEyePose
{
    DMat4  headPose{1.0};       // tracking-from-head
    DMat4  recenterInv{1.0};    // rig-from-tracking (recentring: yaw + position)
    DMat4  eyeToHead{1.0};      // head-from-eye (the IPD offset)
    double left = -1.0, right = 1.0, bottom = -1.0, top = 1.0;   // frustum tangents, GL sense
    double worldScale = 1.0;    // scene units per real metre
};

// The eye's camera, traced at width x height.
[[nodiscard]] CameraData BuildVrEyeCamera(const Camera& rig, const VrEyePose& eye, float time, uint32_t width, uint32_t height);

} // namespace bhr
