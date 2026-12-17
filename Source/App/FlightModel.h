#pragma once

// App/FlightModel.h - the piloted ship of flight mode: its settings, its state, and how
// thruster input and (optionally) the hole's gravity move it. No GUI and no GPU, so it is
// unit-tested (Tests/TestFlightModel.cpp). The physics is Physics/Ship.h.
//
// Keys push the ship instead of moving it, so speed and spin persist. Lengths are in the
// scene's units (GM/c^2 for mass 1), speeds in c, timeRate of ship time per real second.
// With gravity the ship is a unit-mass body on a timelike geodesic and thrust changes its
// momentum; without, it obeys special relativity in the scene's coordinates.

#include "BlackHole/BlackHoleParams.h"
#include "Physics/ShipCoast.h"
#include "View/Camera.h"
#include "Utils/Math.h"

#include <string>

namespace bhr {

// A locked course uses scene lengths and proper time. Looking around does not steer it.
struct StarCourse
{
    enum class Phase { Warp, Manual, Arrest, Accelerate, Cruise, Brake };
    Phase phase = Phase::Manual;
    std::string name;
    DVec3 target{0.0}, direction{0.0};
    double unitsPc = 0, standoff = 0, acceleration = 0;
    double arrest = 0, burn = 0, cruise = 0, remaining = 0;
    enum class Stage { Clear, Align, Charge, Transit, Approach, Settle };
    Stage stage = Stage::Clear;
    DVec3 escape{0}, arrival{0}, force{0};
    DVec3 entry{0}, exit{0}, peak{0}, field{0};
    double clock = 0, duration = 0, power = 0;
    double clearance = 0, ramp = 0;
    const char* action = "COAST";
    bool Warping() const { return phase == Phase::Warp; }
    bool Active() const { return phase != Phase::Manual; }
};

class FlightModel
{
public:
    // ---- settings (saved in user/settings.json) ----
    bool   on          = false;     // flight mode (opt-in)
    bool   gravity     = false;     // the hole acts on the ship (opt-in)
    bool   stabilize   = true;      // stabilised RCS: the ship damps its own spin
    bool   shipView    = true;      // render from the ship's 4-velocity (aberration, Doppler)
    bool   assist = false;
    float  thrust      = 0.003f;     // proper acceleration, c^2 per unit length
    float  turn        = 2.5f;      // angular acceleration from the roll keys, rad/s^2
    float  mouse       = 4.0f;      // mouse: angular speed gained per radian of classic look, 1/s
    float  spinDamping = 1.5f;      // what stabilised RCS removes, 1/s
    float  timeRate    = 5.0f;      // ship time per real second
    int    hudFrame    = 2;         // disk, home hole, automatic
    bool adaptive = true;
    struct LocalBody
    {
        DVec3 radial{0};
        double mu = 0, radius = 0; // geometric units, GM/c^2 and surface radius
        uint64_t id = 0;           // zero identifies the traced hole
        const char* label = "HOLE";
    } local;
    double throttleScale = 1;
    bool bound = false;
    bool Inertial() const { return hudFrame==2 && (!gravity || !bound || course.Active()); }
    bool DiskAxes() const { return hudFrame==0 || Inertial(); }
    const char* Reference() const
    {
        return hudFrame==0 ? "DISK" : hudFrame==1 ? "HOLE" : Inertial() ? "INERTIAL" : local.label;
    }

    StarCourse course;
    // ---- state ----
    DVec3  mom{0.0};                // proper velocity gamma*v (spatial part of u); no upper bound
    DVec3  spin{0.0};               // yaw right, pitch up, roll clockwise, rad/s
    DVec4  u{0.0};                  // 4-velocity u^mu (t, x, y, z); x = 0 when unknown
    DVec4  p{0.0};                  // gravity on: covariant momentum p_mu at the instant shown
    DVec3  pos{0.0};                // gravity on: where the camera was left (hole-relative); the caller
                                    // sets it again after rounding the camera into the tiered position
    DVec3  ship{0.0};               // gravity on: the ship's own position (hole-relative), unrounded
    physics::ShipCoast coast;       // gravity on: the unforced orbit since the last thrust (Physics/ShipCoast.h)
    bool   seeded = false;
    double tau    = 0.0;            // ship (proper) time flown with gravity on
    DVec3  lastMove{0.0};           // the displacement of the last Update, world units (the exact increment,
                                    // for the tiered position: UniverseNav::Move)
    bool   lastReset = false;       // the last Update found a non-finite state and reset the ship
                                    // (stopped where it was); the caller tells the pilot
    bool   blendHeld = false;       // the view's velocity blend is held at 1 by the ship view
    float  prevBlend = 0.0f;        // and is restored to this when it lets go

    // One frame of flight. keys: CameraKey_* array. analogDir (a headset stick): a world-space thrust
    // direction whose length (0..1) is the fraction of full thrust; it replaces the movement keys. Returns true when the ship reached the
    // horizon this frame (gravity is then switched off and the ship stopped). A state that went
    // non-finite (a numerical failure) stops the ship where it was and sets lastReset instead.
    void UpdateAttitude(Camera& camera, double dt, double mouseDx, double mouseDy, double rollDir, bool brake);
    bool Update(Camera& camera, const BlackHoleParams& bp, double dt, const bool* keys,
                double mouseDx, double mouseDy, double rollDir, bool brake, const DVec3* analogDir = nullptr);
    void SetEnabled(bool enable);   // resets speed, spin and ship time
    void Stop();                    // zero speed and spin
    void ResetNonFinite(const char* mode);   // Stop, forget u, set lastReset, log it
    // Speed measured by the hovering observer, in c.
    double Speed(const Camera& camera, const BlackHoleParams& bp) const;
    // The same speed as 1 - v, computed without cancellation (Speed() reads 1.0 in double
    // from gamma ~ 1e8 on; this keeps every digit for the HUD), and its Lorentz factor.
    double SpeedDeficit(const Camera& camera, const BlackHoleParams& bp) const;
    double Gamma(const Camera& camera, const BlackHoleParams& bp) const;
    static constexpr double kMaxGamma = 1e12;   // gravity-off cap on |mom|, so it cannot overflow
    // Gravity-on cap on the Lorentz factor relative to the hovering observer (the one the HUD
    // speed is measured against). ShipThrust projects the thrust with g(N, u) u, which cancels
    // terms of order gamma^2: its rapidity error is ~1e-4 at 1e6, ~2e-2 at 1e7 and the whole
    // thrust at 1e8, where the mass shell (p_t^2 = 1 + |p|^2) also loses its 1. 1e6 keeps both
    // exact to ~1e-4 (1 - v = 5e-13).
    static constexpr double kMaxGammaGravity = 1e6;
    // The most rapidity one frame of thrust or brake applies. Far above either cap anyway, it only
    // keeps cosh(dw) and the metric products from overflowing after a long frame at full thrust.
    static constexpr double kMaxFrameRapidity = 100.0;
    // Attitude in the HUD reference (degrees; roll in radians).
    void Attitude(const Camera& camera, const BlackHoleParams& bp,
                  double& pitchDeg, double& rollRad, double& headingDeg) const;
    // The same from explicit view axes (a headset: the head, not the rig): fwd and up of the viewer,
    // relPos = viewer minus the hole.
    void Attitude(const DVec3& fwd, const DVec3& up, const DVec3& relPos,
                  double& pitchDeg, double& rollRad, double& headingDeg) const;
    // Level the horizon in the HUD reference and stop the spin.
    void Level(Camera& camera, const BlackHoleParams& bp);
};

} // namespace bhr
