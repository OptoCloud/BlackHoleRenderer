#pragma once

// Scene/CameraData.h - the camera block the GPU passes read, without the Camera class.

#include "Utils/Math.h"

namespace bhr {

// GPU-uploadable camera uniform data (std140/std430 compatible layout).
// All matrices are float32: the GPU doesn't benefit from double precision here.
struct CameraData {
    Mat4 view;
    Mat4 proj;
    Mat4 invView;
    Mat4 invProj;
    Mat4 viewProj;
    // CAMERA-RELATIVE (no translation): it only turns NDC into ray directions.
    // With the camera position folded in, float32 kept ~7 digits of a position
    // 10^4..10^5 M out, and a narrow field of view lost its aim: at 10^4 M and
    // 3 degrees the hole sat ~0.7 degrees off centre and at 10^5 M it smeared
    // into a stripe.
    Mat4 invViewProj;
    Vec3 positionWS;
    float time;
    Vec2 resolution;
    float nearPlane;
    float farPlane;
};

// A view matrix with its translation removed (rotation only): what CameraData::
// invViewProj is built from.
inline DMat4 CameraRelative(DMat4 view)
{
    view[3] = DVec4(0.0, 0.0, 0.0, 1.0);
    return view;
}

// CameraData for a camera at `position` looking at `target` (Z up), for auxiliary
// renders such as the far tier's probe of the unresolved hole.
CameraData LookAtCameraData(const DVec3& position, const DVec3& target, double fovY, double aspect,
                            double nearPlane, double farPlane, const Vec2& resolution);

} // namespace bhr
