#include "Camera.h"

#include <algorithm>
#include <cmath>

namespace bhr {

// Z-up coordinate system conventions:
//   X = right (at azimuth=0, elevation=0)
//   Y = forward (into the screen at default orbit)
//   Z = up
//
// Orbit camera: spherical coordinates around m_target.
//   azimuth  = angle in XY plane from +X axis, CCW when viewed from +Z
//   elevation = angle above/below XY plane
//
// Camera position from orbit parameters:
//   x = target.x + distance * cos(elevation) * cos(azimuth)
//   y = target.y + distance * cos(elevation) * sin(azimuth)
//   z = target.z + distance * sin(elevation)

namespace {

DVec3 SafeNormalize(const DVec3& v, const DVec3& fallback)
{
    double len2 = glm::dot(v, v);
    if (len2 < 1e-18) return fallback;
    return v / std::sqrt(len2);
}

} // namespace

Camera::Camera() = default;
Camera::~Camera() = default;

// --------------------------------------------------------------------------
// Mode switching
// --------------------------------------------------------------------------

void Camera::SetMode(CameraMode mode)
{
    if (mode == m_mode)
        return;

    if (mode == CameraMode::FreeFly)
        SwitchToFreeFly();
    else
        SwitchToOrbit();
}

void Camera::SwitchToFreeFly()
{
    if (m_mode == CameraMode::Orbit) {
        // Preserve the current view: position is derived from orbit,
        // orientation is derived from lookAt towards target.
        m_position = ComputeOrbitPosition();

        // Derive yaw/pitch from the orbit direction
        DVec3 dir = glm::normalize(m_target - m_position);
        m_yaw   = std::atan2(dir.y, dir.x);
        m_pitch = std::asin(glm::clamp(dir.z, -1.0, 1.0));

        // Build orientation quaternion from yaw/pitch
        // Yaw rotates around Z, pitch rotates around the local right axis.
        DQuat qYaw   = glm::angleAxis(m_yaw,   DVec3(0.0, 0.0, 1.0));
        DQuat qPitch = glm::angleAxis(m_pitch,  DVec3(0.0, 0.0, 1.0));
        // We'll just store yaw/pitch and derive orientation in the view matrix.
        // The quaternion is kept for API consumers but recomputed from yaw/pitch.
        m_orientation = qYaw * glm::angleAxis(m_pitch, DVec3(1.0, 0.0, 0.0));
        // Normalize for safety.
        m_orientation = glm::normalize(m_orientation);
    }
    m_mode = CameraMode::FreeFly;
}

void Camera::SwitchToOrbit()
{
    if (m_mode == CameraMode::FreeFly) {
        // Derive orbit parameters from the current free-fly state.
        // Forward direction from yaw/pitch:
        DVec3 forward;
        forward.x = std::cos(m_pitch) * std::cos(m_yaw);
        forward.y = std::cos(m_pitch) * std::sin(m_yaw);
        forward.z = std::sin(m_pitch);

        // Place the target some distance along the forward direction.
        m_target = m_position + forward * m_distance;

        // Derive azimuth/elevation from the position relative to target.
        DVec3 offset = m_position - m_target; // from target to camera
        double horizontalDist = std::sqrt(offset.x * offset.x + offset.y * offset.y);
        m_azimuth   = std::atan2(offset.y, offset.x);
        m_elevation = std::atan2(offset.z, horizontalDist);
        m_elevation = glm::clamp(m_elevation, kMinElevation, kMaxElevation);
    }
    m_mode = CameraMode::Orbit;
}

// --------------------------------------------------------------------------
// Orbit mode setters
// --------------------------------------------------------------------------

void Camera::SetTarget(const DVec3& target)     { m_target = target; }
void Camera::SetDistance(double distance)         { m_distance = std::max(kMinDistance, distance); }
void Camera::SetAzimuth(double azimuth)           { m_azimuth = azimuth; }
void Camera::SetElevation(double elevation)       { m_elevation = glm::clamp(elevation, kMinElevation, kMaxElevation); }

// --------------------------------------------------------------------------
// Orbit mode manipulation
// --------------------------------------------------------------------------

void Camera::Rotate(double deltaAzimuth, double deltaElevation)
{
    m_azimuth  += deltaAzimuth;
    m_elevation += deltaElevation;
    m_elevation = glm::clamp(m_elevation, kMinElevation, kMaxElevation);

    // Keep azimuth in [-PI, PI] to avoid precision loss over time.
    if (m_azimuth > PI)
        m_azimuth -= TWO_PI;
    else if (m_azimuth < -PI)
        m_azimuth += TWO_PI;
}

void Camera::Zoom(double deltaDistance)
{
    m_distance = std::max(kMinDistance, m_distance + deltaDistance);
}

void Camera::Pan(double deltaX, double deltaY)
{
    // Pan moves the target in the camera's local right and up directions.
    // Right = cross(forward, up) where forward = normalize(target - eye)
    // and up = Z in our coordinate system.
    DVec3 eye = ComputeOrbitPosition();
    DVec3 forward = SafeNormalize(m_target - eye, DVec3(1.0, 0.0, 0.0));
    DVec3 right(-std::sin(m_azimuth), std::cos(m_azimuth), 0.0);
    DVec3 up    = SafeNormalize(glm::cross(right, forward), DVec3(0.0, 0.0, 1.0));

    m_target += right * deltaX + up * deltaY;
}

// --------------------------------------------------------------------------
// Free-fly mode setters
// --------------------------------------------------------------------------

void Camera::SetPosition(const DVec3& position)          { m_position = position; }
void Camera::SetOrientation(const DQuat& orientation)
{
    m_orientation = glm::normalize(orientation);
    // Extract yaw/pitch from the orientation so they stay in sync.
    // Forward in our convention is derived from the quaternion acting on +Y (into screen).
    // But we use yaw/pitch directly for the view matrix, so extract them.
    DVec3 forward = glm::normalize(m_orientation * DVec3(0.0, 1.0, 0.0));
    m_yaw   = std::atan2(forward.y, forward.x);
    m_pitch = std::asin(glm::clamp(forward.z, -1.0, 1.0));
}
void Camera::SetMoveSpeed(double speed)                   { m_moveSpeed = speed; }
void Camera::SetLookSensitivity(double sensitivity)       { m_lookSensitivity = sensitivity; }
void Camera::SetSprintMultiplier(double multiplier)       { m_sprintMultiplier = multiplier; }

// --------------------------------------------------------------------------
// Free-fly mode update
// --------------------------------------------------------------------------

void Camera::Update(double deltaTime, const bool* keys, const Vec2& mouseDelta)
{
    if (m_mode != CameraMode::FreeFly)
        return;

    // ---- Mouse look ----
    // A level camera (never rolled) turns about the world's Z and keeps its horizon.
    // Once it has been rolled it turns about its own axes instead, and keeps the roll.
    if (m_roll == 0.0)
    {
        m_yaw   -= static_cast<double>(mouseDelta.x) * m_lookSensitivity;
        m_pitch -= static_cast<double>(mouseDelta.y) * m_lookSensitivity;

        // Clamp pitch to avoid flipping.
        m_pitch = glm::clamp(m_pitch, kMinElevation, kMaxElevation);

        // Wrap yaw.
        if (m_yaw > PI)
            m_yaw -= TWO_PI;
        else if (m_yaw < -PI)
            m_yaw += TWO_PI;
    }
    else if (mouseDelta.x != 0.0f || mouseDelta.y != 0.0f)
        RotateLocal(static_cast<double>(mouseDelta.x) * m_lookSensitivity,
                    -static_cast<double>(mouseDelta.y) * m_lookSensitivity, 0.0);

    // ---- The camera's own axes: movement is relative to the camera, roll included ----
    DVec3 forward, right, worldUp;
    GetBasis(forward, right, worldUp);

    // ---- Movement ----
    double speed = m_moveSpeed;
    if (keys[CameraKey_Sprint])
        speed *= m_sprintMultiplier;

    DVec3 velocity(0.0);

    if (keys[CameraKey_Forward])  velocity += forward;
    if (keys[CameraKey_Back])     velocity -= forward;
    if (keys[CameraKey_Right])    velocity += right;
    if (keys[CameraKey_Left])     velocity -= right;
    if (keys[CameraKey_Up])       velocity += worldUp;
    if (keys[CameraKey_Down])     velocity -= worldUp;

    if (glm::dot(velocity, velocity) > 0.0)
        velocity = glm::normalize(velocity);

    m_position += velocity * speed * deltaTime;

    // Update the stored quaternion to stay in sync with yaw/pitch/roll.
    DQuat qYaw   = glm::angleAxis(m_yaw,   DVec3(0.0, 0.0, 1.0));
    DQuat qPitch = glm::angleAxis(m_pitch,  DVec3(1.0, 0.0, 0.0));
    m_orientation = glm::normalize(qYaw * qPitch * glm::angleAxis(m_roll, DVec3(0.0, 1.0, 0.0)));
}

void Camera::GetBasis(DVec3& forward, DVec3& right, DVec3& up) const
{
    forward = DVec3(std::cos(m_pitch) * std::cos(m_yaw), std::cos(m_pitch) * std::sin(m_yaw), std::sin(m_pitch));
    const DVec3 levelRight(std::sin(m_yaw), -std::cos(m_yaw), 0.0);        // pole-safe
    const DVec3 levelUp = SafeNormalize(glm::cross(levelRight, forward), DVec3(0.0, 0.0, 1.0));
    const double cr = std::cos(m_roll), sr = std::sin(m_roll);
    up    = cr * levelUp + sr * levelRight;        // matches GetViewMatrix()
    right = cr * levelRight - sr * levelUp;
}

void Camera::RotateLocal(double yawRight, double pitchUp, double rollCw)
{
    if (m_mode != CameraMode::FreeFly)
        return;
    DVec3 f, r, u;
    GetBasis(f, r, u);
    // Turn right about up.
    {
        const double c = std::cos(yawRight), s = std::sin(yawRight);
        const DVec3 f2 = c * f + s * r, r2 = c * r - s * f;
        f = f2; r = r2;
    }
    // Pitch up about right.
    {
        const double c = std::cos(pitchUp), s = std::sin(pitchUp);
        const DVec3 f2 = c * f + s * u, u2 = c * u - s * f;
        f = f2; u = u2;
    }
    // Roll clockwise about forward.
    {
        const double c = std::cos(rollCw), s = std::sin(rollCw);
        const DVec3 u2 = c * u + s * r;
        u = u2;
    }
    f = glm::normalize(f);
    // Back to yaw / pitch / roll. Straight up or down the yaw is free: keep the old one.
    if (std::hypot(f.x, f.y) > 1e-9)
        m_yaw = std::atan2(f.y, f.x);
    m_pitch = std::asin(glm::clamp(f.z, -1.0, 1.0));
    const DVec3 fwd(std::cos(m_pitch) * std::cos(m_yaw), std::cos(m_pitch) * std::sin(m_yaw), std::sin(m_pitch));
    const DVec3 levelRight(std::sin(m_yaw), -std::cos(m_yaw), 0.0);
    const DVec3 levelUp = SafeNormalize(glm::cross(levelRight, fwd), DVec3(0.0, 0.0, 1.0));
    m_roll = std::atan2(glm::dot(u, levelRight), glm::dot(u, levelUp));
    if (m_roll == 0.0)
        m_roll = 1e-12;     // stay in own-axes look: a rolled camera does not snap back to level look

    DQuat qYaw   = glm::angleAxis(m_yaw,   DVec3(0.0, 0.0, 1.0));
    DQuat qPitch = glm::angleAxis(m_pitch, DVec3(1.0, 0.0, 0.0));
    m_orientation = glm::normalize(qYaw * qPitch * glm::angleAxis(m_roll, DVec3(0.0, 1.0, 0.0)));
}

// --------------------------------------------------------------------------
// Shared setters
// --------------------------------------------------------------------------

void Camera::SetFovY(double fovY)            { m_fovY = fovY; }
void Camera::SetNearPlane(double nearPlane)   { m_nearPlane = nearPlane; }
void Camera::SetFarPlane(double farPlane)     { m_farPlane = farPlane; }
void Camera::SetTime(float time)              { m_time = time; }
void Camera::SetResolution(const Vec2& res)   { m_resolution = res; }

// --------------------------------------------------------------------------
// Position / orientation helpers
// --------------------------------------------------------------------------

DVec3 Camera::ComputeOrbitPosition() const
{
    double cosElev = std::cos(m_elevation);
    double sinElev = std::sin(m_elevation);
    double cosAzim = std::cos(m_azimuth);
    double sinAzim = std::sin(m_azimuth);

    return m_target + DVec3(
        m_distance * cosElev * cosAzim,
        m_distance * cosElev * sinAzim,
        m_distance * sinElev
    );
}

DVec3 Camera::GetWorldPosition() const
{
    if (m_mode == CameraMode::Orbit)
        return ComputeOrbitPosition();
    return m_position;
}

DVec3 Camera::GetForward() const
{
    if (m_mode == CameraMode::Orbit) {
        DVec3 eye = ComputeOrbitPosition();
        return glm::normalize(m_target - eye);
    }

    // Free-fly: forward from yaw/pitch.
    DVec3 forward;
    forward.x = std::cos(m_pitch) * std::cos(m_yaw);
    forward.y = std::cos(m_pitch) * std::sin(m_yaw);
    forward.z = std::sin(m_pitch);
    return glm::normalize(forward);
}

// --------------------------------------------------------------------------
// Pose by position + yaw/pitch
// --------------------------------------------------------------------------

void Camera::SetLook(const DVec3& position, double yaw, double pitch, double roll)
{
    m_mode     = CameraMode::FreeFly;
    m_position = position;
    // Keep yaw in [-PI, PI] like Update() does.
    m_yaw   = std::remainder(yaw, TWO_PI);
    m_pitch = glm::clamp(pitch, kMinElevation, kMaxElevation);
    m_roll  = std::remainder(roll, TWO_PI);

    // Same quaternion Update() keeps in sync with yaw/pitch/roll.
    DQuat qYaw   = glm::angleAxis(m_yaw,   DVec3(0.0, 0.0, 1.0));
    DQuat qPitch = glm::angleAxis(m_pitch, DVec3(1.0, 0.0, 0.0));
    m_orientation = glm::normalize(qYaw * qPitch * glm::angleAxis(m_roll, DVec3(0.0, 1.0, 0.0)));
}

double Camera::GetYaw() const
{
    DVec3 f = GetForward();
    return std::atan2(f.y, f.x);
}

double Camera::GetPitch() const
{
    DVec3 f = GetForward();
    return std::asin(glm::clamp(f.z, -1.0, 1.0));
}

// --------------------------------------------------------------------------
// View matrices
// --------------------------------------------------------------------------

DMat4 Camera::ComputeOrbitViewMatrix() const
{
    DVec3 eye     = ComputeOrbitPosition();
    DVec3 forward = SafeNormalize(m_target - eye, DVec3(1.0, 0.0, 0.0));

    // The "right" vector is derived purely from the azimuth, so it lies in the
    // XY plane (level horizon, no roll) and is well-defined for ALL elevations
    // including straight up/down — no cross(forward, worldUp) singularity, no
    // gimbal flip. It equals cross(forward, +Z) everywhere away from the pole.
    DVec3 right(-std::sin(m_azimuth), std::cos(m_azimuth), 0.0);
    DVec3 up = SafeNormalize(glm::cross(right, forward), DVec3(0.0, 0.0, 1.0));
    return glm::lookAt(eye, m_target, up);
}

DMat4 Camera::ComputeFreeFlyViewMatrix() const
{
    // Compute forward, right, up from yaw/pitch.
    DVec3 forward;
    forward.x = std::cos(m_pitch) * std::cos(m_yaw);
    forward.y = std::cos(m_pitch) * std::sin(m_yaw);
    forward.z = std::sin(m_pitch);
    forward = glm::normalize(forward);

    // Yaw-derived horizontal right vector: level horizon, singularity-free at
    // the +/-Z poles (equals cross(forward, +Z) elsewhere).
    DVec3 right(std::sin(m_yaw), -std::cos(m_yaw), 0.0);
    DVec3 up = SafeNormalize(glm::cross(right, forward), DVec3(0.0, 0.0, 1.0));
    // Roll: rotate the level up vector around forward (positive = camera rolls clockwise).
    if (m_roll != 0.0)
        up = std::cos(m_roll) * up + std::sin(m_roll) * right;

    // lookAt along forward, built at the origin and then translated: lookAt(position,
    // position + forward) lost the direction far out (about a degree at 1e15, snapped to the
    // axes from about 1e16).
    DMat4 view = glm::lookAt(DVec3(0.0), forward, up);
    view[3] = DVec4(glm::dmat3(view) * -m_position, 1.0);
    return view;
}

DMat4 Camera::GetViewMatrix() const
{
    if (m_mode == CameraMode::Orbit)
        return ComputeOrbitViewMatrix();
    return ComputeFreeFlyViewMatrix();
}

DMat4 Camera::GetProjectionMatrix(double aspect) const
{
    // glm::perspectiveRH_ZO: right-handed, depth [0, 1] (Vulkan convention).
    // GLM_FORCE_DEPTH_ZERO_TO_ONE makes glm::perspective use ZO automatically,
    // but we call the explicit variant for clarity.
    return glm::perspectiveRH_ZO(m_fovY, aspect, m_nearPlane, m_farPlane);
}

// --------------------------------------------------------------------------
// CameraData for GPU upload
// --------------------------------------------------------------------------

CameraData Camera::GetCameraData(double aspect) const
{
    DMat4 viewD = GetViewMatrix();
    DMat4 projD = GetProjectionMatrix(aspect);
    DMat4 viewProjD = projD * viewD;

    DMat4 invViewD     = glm::inverse(viewD);
    DMat4 invProjD     = glm::inverse(projD);
    DMat4 invViewProjD = glm::inverse(projD * CameraRelative(viewD));

    DVec3 posWS = GetWorldPosition();

    CameraData data{};
    data.view        = Mat4(viewD);
    data.proj        = Mat4(projD);
    data.invView     = Mat4(invViewD);
    data.invProj     = Mat4(invProjD);
    data.viewProj    = Mat4(viewProjD);
    data.invViewProj = Mat4(invViewProjD);
    data.positionWS  = Vec3(posWS);
    data.time        = m_time;
    data.resolution  = m_resolution;
    data.nearPlane   = static_cast<float>(m_nearPlane);
    data.farPlane    = static_cast<float>(m_farPlane);

    return data;
}

CameraData LookAtCameraData(const DVec3& position, const DVec3& target, double fovY, double aspect,
                            double nearPlane, double farPlane, const Vec2& resolution)
{
    const DVec3 fwd = glm::normalize(target - position);
    const DVec3 up  = std::abs(fwd.z) > 0.99 ? DVec3(0.0, 1.0, 0.0) : DVec3(0.0, 0.0, 1.0);
    const DMat4 viewD = glm::lookAt(position, target, up);
    const DMat4 projD = glm::perspectiveRH_ZO(fovY, aspect, nearPlane, farPlane);

    CameraData data{};
    data.view        = Mat4(viewD);
    data.proj        = Mat4(projD);
    data.invView     = Mat4(glm::inverse(viewD));
    data.invProj     = Mat4(glm::inverse(projD));
    data.viewProj    = Mat4(projD * viewD);
    data.invViewProj = Mat4(glm::inverse(projD * CameraRelative(viewD)));
    data.positionWS  = Vec3(position);
    data.resolution  = resolution;
    data.nearPlane   = static_cast<float>(nearPlane);
    data.farPlane    = static_cast<float>(farPlane);
    return data;
}

} // namespace bhr
