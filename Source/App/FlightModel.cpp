#include "App/FlightModel.h"

#include "Physics/RelativisticSpeed.h"
#include "Physics/Ship.h"
#include "Utils/Log.h"

#include <algorithm>
#include <cmath>

namespace bhr {

namespace {
bool IsFinite(const DVec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool IsFinite(const DVec4& v) { return std::isfinite(v.x) && IsFinite(DVec3(v.y, v.z, v.w)); }
} // namespace

void FlightModel::SetEnabled(bool enable)
{
    on = enable;
    Stop();
    u   = DVec4(0.0);
    tau = 0.0;
}

void FlightModel::Stop()
{
    course = {};
    local = {};
    bound = false;
    throttleScale = 1;
    mom  = DVec3(0.0);
    spin = DVec3(0.0);
    seeded = false;
}

void FlightModel::ResetNonFinite(const char* mode)
{
    LOG_WARN("flight ({}): the ship's state became non-finite and was reset; stopped where it was", mode);
    Stop();
    u = DVec4(0.0);
    lastMove  = DVec3(0.0);
    lastReset = true;
}

double FlightModel::Speed(const Camera& camera, const BlackHoleParams& bp) const
{
    // Without gravity the ship obeys special relativity in the scene's coordinates, and its
    // speed is that model's own: |u| / sqrt(1 + |u|^2). (Measuring it against a hovering
    // observer of the curved metric would mix two models: near light speed the reading
    // jumped as the coordinate velocity crossed the metric's light cone.)
    if (!gravity || local.id || u.x <= 0.0)
    {
        const double u2 = glm::dot(mom, mom);
        return std::sqrt(u2 / (1.0 + u2));
    }
    // With gravity: the speed the hovering observer at the ship's position measures.
    return physics::ShipSpeedOfU(camera.GetWorldPosition() - bp.center, u, bp.mass, bp.spin);
}

double FlightModel::Gamma(const Camera& camera, const BlackHoleParams& bp) const
{
    if (!gravity || local.id || u.x <= 0.0)
        return std::sqrt(1.0 + glm::dot(mom, mom));
    const DVec3 rel = camera.GetWorldPosition() - bp.center;
    const double g = -physics::Dot<double>(physics::Metric<double>(rel, bp.mass, bp.spin), u,
                                           physics::ShipHoverObserver(rel, bp.mass, bp.spin));
    return std::max(g, 1.0);
}

double FlightModel::SpeedDeficit(const Camera& camera, const BlackHoleParams& bp) const
{
    if (!gravity || local.id || u.x <= 0.0)
    {
        // 1 - p / sqrt(1 + p^2) = 1 / (sqrt(1 + p^2) (sqrt(1 + p^2) + p)), p = |mom|: no cancellation.
        const double p = glm::length(mom), G = std::sqrt(1.0 + p * p);
        return 1.0 / (G * (G + p));
    }
    return physics::SpeedDeficitFromGamma(Gamma(camera, bp));
}

// Keep the camera's own Euler convention for inertial flight. Local frames
// share the same basis calculation on the desktop and in a headset.
void FlightModel::Attitude(const Camera& camera, const BlackHoleParams& bp,
                           double& pitchDeg, double& rollRad, double& headingDeg) const
{
    const double deg = 180.0 / PI;
    const DVec3 holeRel = camera.GetWorldPosition() - bp.center;
    const double rl = glm::length(hudFrame==2 ? local.radial : holeRel);
    if (DiskAxes() || rl < 1e-9 || camera.GetMode() != CameraMode::FreeFly)
    {
        pitchDeg = camera.GetPitch() * deg;
        rollRad  = camera.GetRoll();
        headingDeg = std::fmod(camera.GetYaw() * deg, 360.0);
        if (headingDeg < 0.0) headingDeg += 360.0;
        return;
    }
    DVec3 f, r, u;
    camera.GetBasis(f, r, u);
    Attitude(f, u, holeRel, pitchDeg, rollRad, headingDeg);
}

void FlightModel::Attitude(const DVec3& f, const DVec3& u, const DVec3& holeRel,
                           double& pitchDeg, double& rollRad, double& headingDeg) const
{
    const double deg = 180.0 / PI;
    const DVec3 rel = hudFrame==2 ? local.radial : holeRel;
    const double rl  = glm::length(rel);
    // The reference's zenith: the disk's spin axis (+Z) or away from the selected body.
    const DVec3 zen = (DiskAxes() || rl < 1e-9) ? DVec3(0.0, 0.0, 1.0) : rel / rl;
    pitchDeg = std::asin(std::clamp(glm::dot(f, zen), -1.0, 1.0)) * deg;
    DVec3 lr = glm::cross(f, zen);
    const double lrl = glm::length(lr);
    lr = lrl > 1e-9 ? lr / lrl : glm::cross(u, f);               // looking straight up or down
    const DVec3 lu = glm::cross(lr, f);
    rollRad = std::atan2(glm::dot(u, lr), glm::dot(u, lu));
    if (DiskAxes() || rl < 1e-9)
        headingDeg = std::atan2(f.y, f.x) * deg;                  // the camera's yaw about +Z
    else
    {
        DVec3 north = DVec3(0.0, 0.0, 1.0) - zen.z * zen;
        const double nl = glm::length(north);
        north = nl > 1e-9 ? north / nl : DVec3(1.0, 0.0, 0.0);
        const DVec3 east = glm::cross(north, zen);
        headingDeg = std::atan2(glm::dot(f, east), glm::dot(f, north)) * deg;
    }
    headingDeg = std::fmod(headingDeg, 360.0);
    if (headingDeg < 0.0) headingDeg += 360.0;
}

void FlightModel::Level(Camera& camera, const BlackHoleParams& bp)
{
    if (DiskAxes())
        camera.SetLook(camera.GetWorldPosition(), camera.GetYaw(), camera.GetPitch(), 0.0);
    else
    {
        double p, roll, hdg;
        Attitude(camera, bp, p, roll, hdg);
        camera.RotateLocal(0.0, 0.0, -roll);
    }
    spin = DVec3(0.0);
}

void FlightModel::UpdateAttitude(Camera& camera, double dt, double mouseDx, double mouseDy, double rollDir, bool brake)
{
    // ---- Attitude: the mouse and the roll keys add spin, which persists. Stabilised RCS
    //      damps it; with that off the ship turns until the pilot counters it. ----
    const double sens = camera.GetLookSensitivity();
    spin.x += mouseDx * sens * mouse;
    spin.y -= mouseDy * sens * mouse;
    spin.z += rollDir * turn * dt;
    const double damp = (stabilize ? static_cast<double>(spinDamping) : 0.0) + (brake ? 6.0 : 0.0);
    if (damp > 0.0) spin *= std::exp(-damp * dt);
    if (glm::dot(spin, spin) > 1e-16)
        camera.RotateLocal(spin.x * dt, spin.y * dt, spin.z * dt);
}

bool FlightModel::Update(Camera& camera, const BlackHoleParams& bp, double dt, const bool* keys,
                         double mouseDx, double mouseDy, double rollDir, bool brake, const DVec3* analogDir)
{
    const double M = bp.mass, a = bp.spin;
    lastMove  = DVec3(0.0);
    lastReset = false;

    UpdateAttitude(camera, dt, mouseDx, mouseDy, rollDir, brake);

    // ---- Thrust: a proper acceleration along the ship's own axes, for dT of ship time ----
    DVec3 fwd, right, up;
    camera.GetBasis(fwd, right, up);
    DVec3 dir(0.0);
    if (keys[CameraKey_Forward]) dir += fwd;
    if (keys[CameraKey_Back])    dir -= fwd;
    if (keys[CameraKey_Right])   dir += right;
    if (keys[CameraKey_Left])    dir -= right;
    if (keys[CameraKey_Up])      dir += up;
    if (keys[CameraKey_Down])    dir -= up;
    double fraction = 1.0;
    if (analogDir)
    {
        dir      = *analogDir;
        fraction = std::min(1.0, glm::length(dir));
    }
    const bool thrusting = glm::dot(dir, dir) > 1e-12;
    if (thrusting) dir = glm::normalize(dir);
    const bool stopping = brake || (assist && !gravity && !thrusting);
    if (adaptive && !stopping && !keys[CameraKey_Sprint]) fraction *= throttleScale;
    if (stopping) fraction = 1.0; // a centred analog stick still has full brake authority
    const double acc = static_cast<double>(thrust) * fraction * (keys[CameraKey_Sprint] ? 4.0 : 1.0);
    const double dT  = dt * static_cast<double>(timeRate);
    const double dw  = std::min(acc * dT, kMaxFrameRapidity);       // rapidity gained this frame
    DVec3 rel = camera.GetWorldPosition() - bp.center;

    if (!gravity || local.id)
    {
        // Local engine impulse in the stationary system frame.
        seeded = false;
        const DVec3 before = mom;
        const double impulse = stopping ? std::min(dw, std::asinh(glm::length(before))) : dw;
        if (stopping) mom = physics::FlatBrake(before, impulse);
        else if (thrusting) mom = physics::FlatThrust(before, dir, impulse);
        course.force = stopping && impulse > 0 ? -glm::normalize(before) : dir;
        course.power = dw > 0 && (stopping || thrusting) ? fraction * impulse / dw : 0;
        course.action = stopping && impulse > 0 ? "BRAKE" : thrusting && !stopping ? "THRUST" : "COAST";
        // Thrust adds rapidity, so |mom| grows exponentially: hold gamma at kMaxGamma (1 - v ~
        // 5e-25) so it can never overflow. The ship still never reaches c.
        const double pm = glm::length(mom);
        if (pm > kMaxGamma) mom *= kMaxGamma / pm;
        if (!IsFinite(mom))
        {
            ResetNonFinite("gravity off");
            return false;
        }
        // Integrate the boost over the frame, including a partial last brake
        // pulse. The hyperbolic half-angle form also works for sideways burns.
        lastMove = (stopping || thrusting) && acc > 0 && pm <= kMaxGamma ?
            (before + mom) * (std::tanh(impulse * 0.5) / acc) : mom * dT;
        if (gravity && local.id)
        {
            // Split the weak-field gravity kick around each drift. Keep the
            // exact flat-space impulse above as the engine contribution.
            const auto gravityAt = [&](const DVec3& x) {
                const double r=std::max(local.radius,glm::length(x));
                return x*(-local.mu/(r*r*r));
            };
            const double r=std::max(local.radius,glm::length(local.radial));
            const double angle=dT*std::sqrt(local.mu/(r*r*r));
            const int count=int(std::clamp(std::ceil(angle/.02),1.,256.));
            const double h=dT/count;
            const DVec3 drift=lastMove/double(count);
            DVec3 dv(0);
            lastMove=DVec3(0);
            for (int i=0;i<count;++i)
            {
                dv+=gravityAt(local.radial+lastMove)*(.5*h);
                lastMove+=drift+dv*h;
                dv+=gravityAt(local.radial+lastMove)*(.5*h);
            }
            mom+=dv;
            tau+=dT;
        }
        rel += lastMove;
        camera.SetPosition(bp.center + rel);

        // The 4-velocity the camera sees with: the proper velocity `mom` taken relative to the
        // slice-normal observer, through the same rest-space isometry the camera rays use
        // (TetradKS.hlsl CameraDirNormalKS), u = gamma uN + (0, h^(-1/2) mom). Timelike at every
        // speed and every place. (Normalising the coordinate velocity (1, v) with the curved
        // metric, as before, went spacelike near light speed close to the hole: u fell to 0,
        // and the aberration and Doppler switched off and on as the ship flew.)
        u = physics::FlatShipFourVelocity(rel, mom, M, a);
        return false;
    }

    course.power = brake || thrusting ? fraction : 0;
    course.action = brake ? "BRAKE" : thrusting ? "THRUST" : "COAST";
    // ---- Gravity on: a unit-mass body on a timelike geodesic of the hole (Physics/Ship.h) ----
    if (!seeded || glm::length(rel - pos) > 1e-9 * (1.0 + glm::length(rel)))
    {
        // Start (or restart after the camera was placed elsewhere) from the current motion.
        // Hold gamma at kMaxGammaGravity (also a ship that arrives faster, from gravity off).
        p = physics::ShipSeed(rel, mom, M, a);
        physics::ShipLimitGamma(p, rel, kMaxGammaGravity, M, a);
        ship   = rel;
        coast  = physics::ShipCoastBegin(ship, p, M, a);
        seeded = true;
    }
    // A force (thrust, brake) acts at the instant shown and starts a new coast from there.
    // Without one the coast goes on: its grid state is never touched, projected or re-seeded,
    // so the orbit keeps E, L_z and the Carter constant (Physics/ShipCoast.h).
    if (thrusting || brake)
    {
        if (thrusting)
        {
            physics::ShipThrust(p, ship, dir, dw, M, a);
            physics::ShipLimitGamma(p, ship, kMaxGammaGravity, M, a);
        }
        if (brake) physics::ShipBrake(p, ship, dw, M, a);
        coast = physics::ShipCoastBegin(ship, p, M, a);
    }
    physics::ShipPhase shown;
    const physics::ShipCoastResult res = physics::ShipCoastAdvance(coast, dT, M, a, shown);
    const DVec4 pNew(coast.pt, shown.p.x, shown.p.y, shown.p.z);
    const DVec4 uNew = physics::ShipFourVelocity(shown.x, pNew, M, a);
    if (!IsFinite(shown.x) || !IsFinite(pNew) || !IsFinite(uNew))
    {
        // A state that is not finite would put the camera at NaN (the view goes black and
        // stays so). Stop the ship where it was instead; the caller tells the pilot.
        ResetNonFinite("gravity on");
        return false;
    }
    lastMove = shown.x - rel;
    tau += res.tau;
    ship = shown.x;
    p    = pNew;
    camera.SetPosition(bp.center + ship);
    pos = camera.GetWorldPosition() - bp.center;     // what the next frame reads, unless moved

    u   = uNew;
    mom = DVec3(u.y, u.z, u.w);
    if (res.captured)
    {
        // The geodesic ends here: gravity off, ship stopped. The caller tells the pilot.
        gravity = false;
        Stop();
        u = DVec4(0.0);
        return true;
    }
    return false;
}

} // namespace bhr
