#include "App/State/Ship.h"

#include "App/FlightModel.h"
#include "App/State/Scene.h"
#include "Universe/NearStars.h"

#include <algorithm>
#include <cmath>

namespace bhr {

bool SetFlightMode(FlightModel& flight, Camera& camera, bool on)
{
    if (on == flight.on)
        return false;
    flight.SetEnabled(on);
    if (on && camera.GetMode() != CameraMode::FreeFly)
        camera.SwitchToFreeFly();
    return true;
}

bool StartFlightMode(FlightModel& flight, Camera& camera, std::optional<bool> saved)
{
    const bool on = saved.value_or(true);
    flight.on = !on;                      // the loaded value: force a real switch
    SetFlightMode(flight, camera, on);
    return on;
}

const char* StepShip(FlightModel& flight, Scene& scene, const BlackHoleParams& body, double dt, const bool* keys,
                     double mouseDx, double mouseDy, double rollDir, bool brake, const DVec3* analogDir)
{
    SyncNav(scene, body);
    const char* msg = nullptr;
    if (flight.Update(scene.camera, body, dt, keys, mouseDx, mouseDy, rollDir, brake, analogDir))
        msg = "The ship reached the horizon. Gravity on the ship is now off.";
    if (flight.lastReset)                       // FlightModel logs it
        msg = "The ship's state became non-finite and was reset";
    // Apply the displacement to the exact tiered position, and let the camera follow it.
    scene.nav.Move(flight.lastMove);
    scene.camera.SetPosition(body.center + scene.nav.HoleRelative());
    // The ship keeps its own unrounded position; the camera only shows it. Remember where the
    // camera was left, so the next frame knows the ship was not moved by something else.
    flight.pos = scene.camera.GetWorldPosition() - body.center;
    return msg;
}

void RestartShipAt(FlightModel& flight, Scene& scene, const DVec3& rel)
{
    flight.Stop();
    scene.nav.Place(rel);
}

std::string FlyToStar(FlightModel& flight, Scene& scene, const BlackHoleParams& body, const universe::NearStarInfo& star)
{
    const double standoffPc = std::max(200.0 * star.radiusPc, 5.0 / universe::kAuPerPc);
    const DVec3 dir = star.rel / std::max(star.distPc, 1e-30);
    const double travelPc = std::max(star.distPc - standoffPc, 0.0);
    const DVec3 pos = body.center + scene.nav.HoleRelative() + dir * (travelPc * scene.nav.UnitsPerPc());
    flight.Stop();
    scene.camera.SetLook(pos, std::atan2(dir.y, dir.x), std::asin(std::clamp(dir.z, -1.0, 1.0)), 0.0);
    return "Flying to " + universe::StarDesignation(star.id);
}

} // namespace bhr
