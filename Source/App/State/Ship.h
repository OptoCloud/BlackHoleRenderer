#pragma once

// App/State/Ship.h - the ship in the scene: flight mode on and off, a flight step that keeps
// the camera and its tiered place (UniverseNav) together, a restart where a preset or a
// scenario put the camera, and the jump to a generated star. Free functions over the
// FlightModel, the Scene and the traced body's parameters; what they report is returned as
// text for the GUI's toast. Pure CPU (AppCore), tested in Tests/TestShipState.cpp.

#include "Utils/Math.h"

#include <optional>
#include <string>

namespace bhr {

class  Camera;
class  FlightModel;
struct BlackHoleParams;
struct Scene;
namespace universe { struct NearStarInfo; class NearStarField; }

// Turns flight mode on or off; flight is flown in free-fly. False when it already was.
bool SetFlightMode(FlightModel& flight, Camera& camera, bool on);

// Flight mode at the start of an interactive desktop session: the saved on/off state, on
// when the settings file has none. Applies it fully (the loaded flight.on alone switched
// nothing) and leaves the HUD toggles alone. Returns the state now in effect.
bool StartFlightMode(FlightModel& flight, Camera& camera, std::optional<bool> saved);

// One flight step around `body`: the nav follows the camera first, the ship moves, and the
// exact displacement goes into the nav, which the camera then follows. Returns a message
// (the horizon was reached, the state was reset) or nullptr.
const char* StepShip(FlightModel& flight, Scene& scene, const BlackHoleParams& body, double dt, const bool* keys,
                     double mouseDx, double mouseDy, double rollDir, bool brake, const DVec3* analogDir = nullptr,
                     const universe::NearStarField* field = nullptr);

// A preset or a scenario put the camera at `rel` from the body: the ship stops there (flight
// mode stays as it was) and the tiered position starts over from the camera.
void RestartShipAt(FlightModel& flight, Scene& scene, const DVec3& rel);

std::string EngageWarp(FlightModel& flight, Scene& scene, const BlackHoleParams& body,
                       const universe::NearStarField& field, const universe::NearStarInfo& star, int planet);
void HomeOrbit(FlightModel& flight, Scene& scene, const BlackHoleParams& body);

// Engage a rest-to-rest transfer after braking the existing momentum.
std::string EngageCourse(FlightModel& flight, Scene& scene, const BlackHoleParams& body, const universe::NearStarInfo& star);

// Stops a safe way off a generated star (200 stellar radii, at least 5 AU), facing it.
// Returns the message.
std::string FlyToStar(FlightModel& flight, Scene& scene, const BlackHoleParams& body, const universe::NearStarInfo& star);

} // namespace bhr
