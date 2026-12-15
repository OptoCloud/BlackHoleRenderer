#pragma once

#include "Utils/Math.h"

#include <array>

namespace bhr {

// GPU-uploadable camera uniform data (std140/std430 compatible layout).
// All matrices are float32 — GPU doesn't benefit from double precision here.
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

enum class CameraMode {
    Orbit,
    FreeFly
};

// Input key indices for the FreeFly Update() method.
// Pass a bool array indexed by these values.
enum CameraKey : int {
    CameraKey_Forward  = 0,
    CameraKey_Back     = 1,
    CameraKey_Left     = 2,
    CameraKey_Right    = 3,
    CameraKey_Up       = 4,
    CameraKey_Down     = 5,
    CameraKey_Sprint   = 6,
    CameraKey_Count    = 7
};

class Camera
{
public:
    Camera();
    ~Camera();

    Camera(const Camera&) = delete;
    Camera& operator=(const Camera&) = delete;

    // ---- Mode switching ----
    void SetMode(CameraMode mode);
    CameraMode GetMode() const { return m_mode; }

    // Copies current derived position/orientation when switching modes
    // so the view doesn't jump.
    void SwitchToOrbit();
    void SwitchToFreeFly();

    // ---- Orbit mode parameters ----
    void SetTarget(const DVec3& target);
    void SetDistance(double distance);
    void SetAzimuth(double azimuth);
    void SetElevation(double elevation);

    const DVec3& GetTarget() const { return m_target; }
    double GetDistance() const { return m_distance; }
    double GetAzimuth() const { return m_azimuth; }
    double GetElevation() const { return m_elevation; }

    // Orbit mode manipulation
    void Rotate(double deltaAzimuth, double deltaElevation);
    void Zoom(double deltaDistance);
    void Pan(double deltaX, double deltaY);

    // ---- Free-fly mode parameters ----
    void SetPosition(const DVec3& position);
    void SetOrientation(const DQuat& orientation);
    void SetMoveSpeed(double speed);
    void SetLookSensitivity(double sensitivity);
    void SetSprintMultiplier(double multiplier);

    const DVec3& GetPosition() const { return m_position; }
    const DQuat& GetOrientation() const { return m_orientation; }
    double GetMoveSpeed() const { return m_moveSpeed; }
    double GetLookSensitivity() const { return m_lookSensitivity; }

    // Free-fly mode update: keys is a bool array of CameraKey_Count,
    // mouseDelta is (deltaX, deltaY) in pixels.
    void Update(double deltaTime, const bool* keys, const Vec2& mouseDelta);

    // ---- Shared parameters ----
    void SetFovY(double fovY);
    void SetNearPlane(double nearPlane);
    void SetFarPlane(double farPlane);
    void SetTime(float time);
    void SetResolution(const Vec2& resolution);

    double GetFovY() const { return m_fovY; }
    double GetNearPlane() const { return m_nearPlane; }
    double GetFarPlane() const { return m_farPlane; }

    // ---- Matrix / data retrieval ----
    // These compute matrices based on the current mode.
    DMat4 GetViewMatrix() const;
    DMat4 GetProjectionMatrix(double aspect) const;

    // Build the full CameraData struct for GPU upload.
    CameraData GetCameraData(double aspect) const;

    // Convenience: world-space position derived from current mode.
    DVec3 GetWorldPosition() const;

    // Convenience: forward direction in world space.
    DVec3 GetForward() const;

    // ---- Pose by eye position + yaw/pitch (timeline keyframes) ----
    // Switches to FreeFly and sets the eye, yaw (radians, around +Z from +X) and
    // pitch (radians above the XY plane, clamped to +-89 deg). Orbit and free-fly
    // views are identical for the same eye + forward (both derive the level right
    // vector from yaw), so GetWorldPosition() + GetYaw()/GetPitch() captured in either
    // mode reproduce the view exactly through SetLook().
    // (Do not round-trip through Get/SetOrientation: SetOrientation reads forward as
    // q*(0,1,0) while the free-fly quaternion maps +X to forward, a 90 deg mismatch.)
    // roll (radians) cants the view around the forward axis: positive rolls the
    // camera clockwise, so the scene appears rotated counter-clockwise on screen. Free-fly only; mouse look keeps it.
    void SetLook(const DVec3& position, double yaw, double pitch, double roll = 0.0);

    // Free-fly: turn about the camera's OWN axes (radians): right about its up, up about
    // its right, clockwise about its forward. Keeps the roll and passes over the poles.
    void RotateLocal(double yawRight, double pitchUp, double rollCw);
    // Free-fly: the camera's own axes in the world, roll included.
    void GetBasis(DVec3& forward, DVec3& right, DVec3& up) const;

    // Yaw/pitch of the current view direction, valid in BOTH modes (from GetForward()).
    double GetYaw() const;
    double GetPitch() const;
    double GetRoll() const { return m_mode == CameraMode::FreeFly ? m_roll : 0.0; }

private:
    // Compute orbit camera position from spherical parameters.
    DVec3 ComputeOrbitPosition() const;

    // Compute the view matrix for orbit mode.
    DMat4 ComputeOrbitViewMatrix() const;

    // Compute the view matrix for free-fly mode.
    DMat4 ComputeFreeFlyViewMatrix() const;

    // ---- Mode ----
    CameraMode m_mode = CameraMode::Orbit;

    // ---- Orbit state ----
    DVec3  m_target   = DVec3(0.0, 0.0, 0.0);
    double m_distance  = 10.0;
    double m_azimuth   = 0.0;     // radians, rotation around Z (up)
    double m_elevation = 0.4;     // radians, angle from equatorial plane

    // ---- Free-fly state ----
    DVec3 m_position    = DVec3(10.0, 0.0, 0.0);
    DQuat m_orientation = DQuat(1.0, 0.0, 0.0, 0.0); // identity
    double m_yaw   = 0.0;  // accumulated yaw (radians)
    double m_pitch = 0.0;  // accumulated pitch (radians)
    double m_roll  = 0.0;  // cant around forward (radians), set by SetLook

    double m_moveSpeed        = 5.0;
    double m_lookSensitivity  = 0.002;
    double m_sprintMultiplier = 3.0;

    // ---- Shared ----
    double m_fovY      = 60.0 * PI / 180.0;
    double m_nearPlane = 0.01;
    double m_farPlane  = 100000.0;
    float  m_time      = 0.0f;
    Vec2   m_resolution = Vec2(1920.0f, 1080.0f);

    // Elevation clamp limits (avoid gimbal lock at poles).
    // 89 degrees in radians = 89 * PI / 180.
    static constexpr double kMinElevation = -89.0 * PI / 180.0;
    static constexpr double kMaxElevation =  89.0 * PI / 180.0;

    // Minimum orbit distance.
    static constexpr double kMinDistance = 0.01;
};

} // namespace bhr
