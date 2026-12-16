// One headset eye's camera (App/State/VrEye.h).

#include "App/State/VrEye.h"
#include "Scene/Camera.h"

namespace bhr {

CameraData BuildVrEyeCamera(const Camera& rig, const VrEyePose& eye, float time, uint32_t width, uint32_t height)
{
    const double scale = eye.worldScale;

    DMat4 rigFromHead = eye.recenterInv * eye.headPose;
    rigFromHead[3] = DVec4(DVec3(rigFromHead[3]) * scale, 1.0);

    DMat4 headFromEye = eye.eyeToHead;
    headFromEye[3] = DVec4(DVec3(headFromEye[3]) * scale, 1.0);

    const DMat4 worldFromRig = glm::inverse(rig.GetViewMatrix());
    const DMat4 worldFromEye = worldFromRig * rigFromHead * headFromEye;
    const DMat4 viewD        = glm::inverse(worldFromEye);

    // Off-axis frustum straight from the headset's per-eye tangents. The shaders
    // only unproject NDC through invViewProj, so any valid projection works.
    const double l = eye.left, r = eye.right, b = eye.bottom, t = eye.top;
    const double n = rig.GetNearPlane();
    const double f = rig.GetFarPlane();
    const DMat4 projD     = glm::frustumRH_ZO(l * n, r * n, b * n, t * n, n, f);
    const DMat4 viewProjD = projD * viewD;

    CameraData data{};
    data.view        = Mat4(viewD);
    data.proj        = Mat4(projD);
    data.invView     = Mat4(worldFromEye);
    data.invProj     = Mat4(glm::inverse(projD));
    data.viewProj    = Mat4(viewProjD);
    data.invViewProj = Mat4(glm::inverse(projD * CameraRelative(viewD)));
    data.positionWS  = Vec3(DVec3(worldFromEye[3]));
    data.time        = time;
    data.resolution  = Vec2(static_cast<float>(width), static_cast<float>(height));
    data.nearPlane   = static_cast<float>(n);
    data.farPlane    = static_cast<float>(f);
    return data;
}

} // namespace bhr
