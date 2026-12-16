// A headset eye's camera (App/State/VrEye.h): with the head at the rig's origin it is the
// rig camera; the eye offset and the head's motion arrive in scene units (worldScale) along
// the rig's own axes; the frustum is the headset's off-axis one.

#include "App/State/VrEye.h"
#include "Scene/Camera.h"

#include <gtest/gtest.h>

#include <cmath>

using namespace bhr;

namespace {

void PoseRig(Camera& cam) { cam.SetLook(DVec3(30.0, -12.0, 4.0), 0.7, 0.2, 0.1); }

void ExpectNear(const DVec3& a, const DVec3& b, double tol)
{
    EXPECT_NEAR(a.x, b.x, tol);
    EXPECT_NEAR(a.y, b.y, tol);
    EXPECT_NEAR(a.z, b.z, tol);
}

} // namespace

TEST(VrEye, HeadAtTheRigOriginIsTheRigCamera)
{
    Camera rig;
    PoseRig(rig);
    VrEyePose pose;                                  // identity head, eye and recentring
    const CameraData d = BuildVrEyeCamera(rig, pose, 1.5f, 640, 480);
    ExpectNear(DVec3(d.positionWS), rig.GetWorldPosition(), 1e-4);
    const DMat4 v = rig.GetViewMatrix();
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 3; ++r)
            EXPECT_NEAR(d.view[c][r], static_cast<float>(v[c][r]), 1e-4f);
    EXPECT_FLOAT_EQ(d.time, 1.5f);
    EXPECT_FLOAT_EQ(d.resolution.x, 640.0f);
    EXPECT_FLOAT_EQ(d.resolution.y, 480.0f);

    // The centre of a symmetric frustum looks along the rig's forward axis.
    DVec3 f, rt, up;
    rig.GetBasis(f, rt, up);
    const glm::vec4 p = d.invViewProj * glm::vec4(0.0f, 0.0f, 0.5f, 1.0f);
    ExpectNear(glm::normalize(DVec3(p) / static_cast<double>(p.w)), f, 1e-4);
}

TEST(VrEye, EyeOffsetAndHeadMotionAreScaledAlongTheRigAxes)
{
    Camera rig;
    PoseRig(rig);
    DVec3 f, rt, up;
    rig.GetBasis(f, rt, up);
    VrEyePose pose;
    pose.worldScale = 10.0;
    pose.eyeToHead[3] = DVec4(0.032, 0.0, 0.0, 1.0);      // right eye, 32 mm
    pose.headPose[3]  = DVec4(0.0, 0.5, 0.0, 1.0);        // head 0.5 m up in tracking space
    const CameraData d = BuildVrEyeCamera(rig, pose, 0.0f, 100, 100);
    // Camera space: +X right, +Y up (the view matrix is a right-handed look-along -Z).
    ExpectNear(DVec3(d.positionWS), rig.GetWorldPosition() + rt * 0.32 + up * 5.0, 1e-3);
}

TEST(VrEye, RecentringMovesTheHeadBackToTheRigOrigin)
{
    Camera rig;
    PoseRig(rig);
    VrEyePose pose;
    pose.headPose[3]    = DVec4(1.0, 0.2, -0.4, 1.0);
    pose.recenterInv[3] = DVec4(-1.0, -0.2, 0.4, 1.0);    // the inverse of the head's offset
    const CameraData d = BuildVrEyeCamera(rig, pose, 0.0f, 100, 100);
    ExpectNear(DVec3(d.positionWS), rig.GetWorldPosition(), 1e-4);
}

TEST(VrEye, OffAxisTangentsTiltTheFrustumCentre)
{
    Camera rig;
    PoseRig(rig);
    VrEyePose pose;
    pose.left = -1.2; pose.right = 0.8;                   // a left eye's wider outer half
    const CameraData d = BuildVrEyeCamera(rig, pose, 0.0f, 100, 100);
    // NDC x = 0 is the middle of [l, r] = -0.2 in tangent: the ray leans left of forward.
    DVec3 f, rt, up;
    rig.GetBasis(f, rt, up);
    const glm::vec4 p = d.invViewProj * glm::vec4(0.0f, 0.0f, 0.5f, 1.0f);
    const DVec3 dir = glm::normalize(DVec3(p) / static_cast<double>(p.w));
    EXPECT_NEAR(glm::dot(dir, rt) / glm::dot(dir, f), -0.2, 1e-4);
}
