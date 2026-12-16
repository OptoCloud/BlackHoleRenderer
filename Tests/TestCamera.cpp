#include <gtest/gtest.h>

#include "Scene/Camera.h"

#include <cmath>

using namespace bhr;

namespace {

constexpr double kPi = 3.14159265358979323846;

void ExpectVec(const DVec3& a, const DVec3& b, double tol = 1e-9)
{
    EXPECT_NEAR(a.x, b.x, tol);
    EXPECT_NEAR(a.y, b.y, tol);
    EXPECT_NEAR(a.z, b.z, tol);
}

} // namespace

// The view matrix and GetBasis() must agree on the camera's own axes, roll included.
TEST(Camera, BasisMatchesViewMatrix)
{
    Camera cam;
    cam.SetLook(DVec3(3.0, -2.0, 1.0), 0.7, 0.3, 0.5);
    DVec3 f, r, u;
    cam.GetBasis(f, r, u);
    const DMat4 v = cam.GetViewMatrix();
    // Rows of the rotation part are right, up, -forward.
    ExpectVec(DVec3(v[0][0], v[1][0], v[2][0]), r);
    ExpectVec(DVec3(v[0][1], v[1][1], v[2][1]), u);
    ExpectVec(DVec3(v[0][2], v[1][2], v[2][2]), -f);
}

// Mouse look used to zero the roll. It must keep it.
TEST(Camera, MouseLookKeepsRoll)
{
    Camera cam;
    cam.SetLook(DVec3(10.0, 0.0, 0.0), 0.2, 0.1, 0.6);
    DVec3 f0, r0, u0;
    cam.GetBasis(f0, r0, u0);
    const bool keys[CameraKey_Count] = {};
    cam.Update(0.016, keys, Vec2(25.0f, -10.0f));
    EXPECT_GT(std::abs(cam.GetRoll()), 0.3);
    // A small look turns the view a little; the up vector stays close to where it was.
    DVec3 f1, r1, u1;
    cam.GetBasis(f1, r1, u1);
    EXPECT_GT(glm::dot(u0, u1), 0.99);
    EXPECT_LT(glm::dot(f0, f1), 1.0 - 1e-6);
}

// A rolled camera turns about its own axes: a pure yaw keeps its up vector exactly.
TEST(Camera, RotateLocalTurnsAboutOwnAxes)
{
    Camera cam;
    cam.SetLook(DVec3(0.0), 1.0, -0.4, 0.9);
    DVec3 f0, r0, u0;
    cam.GetBasis(f0, r0, u0);
    cam.RotateLocal(0.3, 0.0, 0.0);
    DVec3 f1, r1, u1;
    cam.GetBasis(f1, r1, u1);
    ExpectVec(u1, u0, 1e-9);
    ExpectVec(f1, std::cos(0.3) * f0 + std::sin(0.3) * r0, 1e-9);

    // A full loop in pitch passes both poles and comes back.
    for (int i = 0; i < 360; ++i)
        cam.RotateLocal(0.0, 2.0 * kPi / 360.0, 0.0);
    DVec3 f2, r2, u2;
    cam.GetBasis(f2, r2, u2);
    ExpectVec(f2, f1, 1e-6);
    ExpectVec(u2, u1, 1e-6);
}

// Up / down / strafe move along the camera's own axes, not the world's.
TEST(Camera, MovesAlongOwnAxes)
{
    Camera cam;
    cam.SetLook(DVec3(0.0), 0.0, 0.0, kPi / 2.0);      // rolled a quarter turn clockwise
    cam.SetMoveSpeed(1.0);
    DVec3 f, r, u;
    cam.GetBasis(f, r, u);
    bool keys[CameraKey_Count] = {};
    keys[CameraKey_Up] = true;
    cam.Update(1.0, keys, Vec2(0.0f));
    ExpectVec(cam.GetWorldPosition(), u, 1e-9);
    EXPECT_NEAR(u.z, 0.0, 1e-9);                        // its up is now horizontal
}

// A camera that was never rolled keeps the level look (horizon stays level).
TEST(Camera, LevelLookStaysLevel)
{
    Camera cam;
    cam.SetLook(DVec3(0.0), 0.3, 0.2, 0.0);
    const bool keys[CameraKey_Count] = {};
    for (int i = 0; i < 50; ++i)
        cam.Update(0.016, keys, Vec2(7.0f, 3.0f));
    EXPECT_EQ(cam.GetRoll(), 0.0);
}

// Far out the free-fly view must still look along the camera's forward vector. Building it as
// lookAt(position, position + forward) lost the direction there (about a degree at 1e15, snapped
// to the axes from about 1e16).
TEST(Camera, FreeFlyViewKeepsItsDirectionFarOut)
{
    for (const double d : {1e3, 1e15, 1e17})
    {
        Camera cam;
        cam.SetLook(DVec3(0.6 * d, 0.8 * d, 0.0), 0.3, 0.1, 0.2);
        DVec3 f, r, u;
        cam.GetBasis(f, r, u);
        const DMat4 v = cam.GetViewMatrix();
        ExpectVec(DVec3(v[0][2], v[1][2], v[2][2]), -f, 1e-12);
        ExpectVec(DVec3(v[0][0], v[1][0], v[2][0]), r, 1e-12);
        ExpectVec(DVec3(v[0][1], v[1][1], v[2][1]), u, 1e-12);
    }
}
