#include "App/State/Ship.h"

#include "App/FlightModel.h"
#include "App/State/Warp.h"
#include "App/State/LocalFlight.h"
#include "App/State/Scene.h"
#include "Universe/NearStars.h"
#include "Physics/Ship.h"

#include <algorithm>
#include <array>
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

namespace {
double StandoffPc(const universe::NearStarInfo& star)
{
    return std::max(200.0 * star.radiusPc, 5.0 / universe::kAuPerPc);
}

// Integral of sinh(a*t) from rest. Half angles retain precision on short legs.
double BurnDistance(double rapidity, double acceleration)
{
    const double s = std::sinh(0.5 * rapidity);
    return 2.0 * s * s / acceleration;
}

void AdvanceCourse(FlightModel& f, double dt)
{
    auto& c = f.course;
    using Phase = StarCourse::Phase;
    const double a = c.acceleration;
    double step = std::min(c.remaining, dt * f.timeRate);
    c.remaining -= step;
    f.lastMove = DVec3(0.0);
    f.lastReset = false;
    // Split at burn boundaries even when a frame spans the entire transfer.
    while (step > 0 && c.Active())
    {
        const double span = c.phase == Phase::Arrest ? c.arrest :
                            c.phase == Phase::Cruise ? c.cruise : c.burn;
        const double t = std::min(step, span);
        const double initial = std::asinh(glm::length(f.mom));
        const double delta = c.phase == Phase::Cruise ? 0 : (c.phase == Phase::Accelerate ? a : -a) * t;
        const DVec3 dir = c.phase == Phase::Arrest ? glm::normalize(f.mom) : c.direction;
        // cosh(w1) - cosh(w0), evaluated without subtracting nearly equal numbers.
        const double travel = delta == 0 ? t * glm::length(f.mom) :
            2 * std::sinh(initial + delta * 0.5) * std::sinh(delta * 0.5) * t / delta;
        f.lastMove += dir * travel;
        f.mom = dir * std::sinh(std::max(0.0, initial + delta));
        step -= t;
        if (c.phase == Phase::Arrest) c.arrest -= t;
        else if (c.phase == Phase::Cruise) c.cruise -= t;
        else c.burn -= t;
        if (t < span) break;
        if (c.phase == Phase::Arrest)
        {
            f.mom = DVec3(0);
            c.phase = Phase::Accelerate;
        }
        else if (c.phase == Phase::Accelerate)
        {
            c.burn = std::asinh(glm::length(f.mom)) / a;
            c.phase = c.cruise > 0 ? Phase::Cruise : Phase::Brake;
        }
        else if (c.phase == Phase::Cruise) c.phase = Phase::Brake;
        else c.phase = Phase::Manual;
    }
    if (c.remaining <= 0 || !c.Active())
    {
        f.lastMove = c.target - c.direction * c.standoff;
        f.mom = DVec3(0);
        c.phase = Phase::Manual;
    }
    c.target -= f.lastMove;
}
} // namespace

std::string EngageCourse(FlightModel& f, Scene& scene, const BlackHoleParams& body, const universe::NearStarInfo& star)
{
    if (!f.on || f.gravity) return "Enable thrusters and turn off gravity for autopilot";
    SyncNav(scene, body);
    StarCourse c;
    c.unitsPc = scene.nav.UnitsPerPc();
    c.target = star.rel * c.unitsPc;
    c.standoff = StandoffPc(star) * c.unitsPc;
    c.acceleration = f.thrust;
    const double w = std::asinh(glm::length(f.mom));
    c.arrest = w / c.acceleration;
    const DVec3 drift = w > 0 ? glm::normalize(f.mom) * BurnDistance(w, c.acceleration) : DVec3(0);
    const DVec3 leg = c.target - drift;
    const double distance = glm::length(leg) - c.standoff;
    if (!(distance > 0)) return "Already inside arrival range after braking";
    c.direction = glm::normalize(leg);
    const double peak = std::min(2 * std::asinh(std::sqrt(distance * c.acceleration * 0.25)),
                                 std::asinh(FlightModel::kMaxGamma));
    c.burn = peak / c.acceleration;
    if (peak == std::asinh(FlightModel::kMaxGamma))
        c.cruise = std::max(0.0, distance - 2 * BurnDistance(peak, c.acceleration)) / std::sinh(peak);
    c.remaining = c.arrest + 2 * c.burn + c.cruise;
    c.phase = w > 0 ? StarCourse::Phase::Arrest : StarCourse::Phase::Accelerate;
    c.name = universe::StarDesignation(star.id);
    f.course = c;
    f.pos = scene.camera.GetWorldPosition() - body.center;
    f.seeded = false;
    if (scene.camera.GetMode()!=CameraMode::FreeFly) scene.camera.SwitchToFreeFly();
    return "Autopilot to " + c.name;
}

void HomeOrbit(FlightModel& f, Scene& scene, const BlackHoleParams& body)
{
    f.SetEnabled(true);
    f.gravity = true;
    const double r = 12 * body.mass, a = body.spin;
    const double x = std::hypot(r,a);
    const double omega = std::copysign(1.,a) / (r*std::sqrt(r/body.mass)+std::abs(a));
    const DVec3 rel(x,0,0);
    const DVec4 tangent(1,0,x*omega,0);
    const double norm = -physics::Dot<double>(physics::Metric<double>(rel,body.mass,a),tangent,tangent);
    f.mom = DVec3(0,x*omega/std::sqrt(norm),0);
    scene.camera.SetLook(body.center+rel,PI,0,0);
    SyncNav(scene,body);
    scene.nav.Place(rel);
}

std::string EngageWarp(FlightModel& f, Scene& scene, const BlackHoleParams& body,
                       const universe::NearStarField& field, const universe::NearStarInfo& star, int planet)
{
    SyncNav(scene,body);
    StarCourse c;
    c.phase = StarCourse::Phase::Warp;
    c.action = "DEPART";
    c.name = universe::StarDesignation(star.id);
    c.unitsPc = scene.nav.UnitsPerPc();
    c.target = star.rel*c.unitsPc;
    c.standoff = std::max(40*star.radiusPc,0.25/universe::kAuPerPc)*c.unitsPc;
    if (planet == -2)
    {
        c.name = "HOME HOLE";
        c.target = -scene.nav.HoleRelative();
        c.standoff = 30*body.mass;
    }
    DVec3 approach = glm::length(c.target)>0 ? glm::normalize(c.target) : DVec3(1,0,0);
    const double km = 1000*c.unitsPc/universe::kMetersPerPc;
    if (planet >= 0)
    {
        const auto planets = field.Planets(star.id);
        if (static_cast<size_t>(planet) >= planets.size()) return "System out of range";
        const auto& p = planets[planet];
        const DVec3 orbit = p.body.orbit.PositionKm(0)*km;
        c.target += orbit;
        c.standoff = std::max(4.,p.ringOuter+2)*p.body.radiusKm*km;
        approach = glm::normalize(glm::normalize(orbit)+DVec3(0,0,0.55));
        c.name += " " + std::to_string(planet+1);
    }
    if (glm::length(c.target) < c.standoff) return "Already in arrival range";
    // A far-side arrival needs a limb approach, otherwise the inbound
    // segment could cross the planet on its way to the lit hemisphere.
    const DVec3 inbound = glm::normalize(c.target);
    if (glm::dot(inbound,approach)<0.2)
    {
        DVec3 side = approach - inbound*glm::dot(inbound,approach);
        if (glm::length(side)<0.01)
            side = glm::cross(inbound,std::abs(inbound.z)<.9 ? DVec3(0,0,1) : DVec3(1,0,0));
        approach = glm::normalize(glm::normalize(side)+0.2*inbound);
    }
    c.arrival = approach*(c.standoff+std::min(c.standoff*0.25,0.12*body.mass));
    DVec3 away = scene.nav.HoleRelative();
    double keepOut = 8*body.mass;
    std::array<universe::NearStarInfo,1> nearby{};
    if (field.NearestInto(scene.nav.GalaxyModelPositionPc(),scene.nav.GalaxyToTierMatrix(),nearby))
    {
        const DVec3 starPos = nearby[0].rel*c.unitsPc;
        if (glm::length(starPos) < glm::length(away))
        {
            away = -starPos;
            keepOut = 3*nearby[0].radiusPc*c.unitsPc;
        }
        for (const auto& p : field.Planets(nearby[0].id))
        {
            const DVec3 pos = starPos+p.body.orbit.PositionKm(0)*km;
            if (glm::length(pos)<glm::length(away)) { away = -pos; keepOut = 3*p.body.radiusKm*km; }
            for (const auto& moon : p.moons)
            {
                const DVec3 m = pos+moon.orbit.PositionKm(0)*km;
                if (glm::length(m)<glm::length(away)) { away = -m; keepOut = 3*moon.radiusKm*km; }
            }
        }
    }
    c.clearance = std::min({0.3*body.mass,0.25*glm::length(away),0.1*glm::length(c.target)});
    c.escape = glm::length(away)>0 ? glm::normalize(away) : approach;
    // Project coasting motion during alignment and charging. Existing
    // outward velocity counts toward clearance, including orbital departures.
    const DVec3 drift = f.mom*(2.5*f.timeRate);
    const DVec3 path = c.target-c.arrival-drift;
    const double range = glm::length(path);
    if (range > 0)
    {
        const DVec3 axis = path/range;
        const double along = -glm::dot(away+drift,axis);
        DVec3 side = away+drift+axis*along;
        if (along>0 && along<range && glm::length(side)<keepOut)
        {
            if (glm::length(side)<1e-10)
                side = glm::cross(axis,std::abs(axis.z)<.9 ? DVec3(0,0,1) : DVec3(1,0,0));
            const DVec3 exit = c.escape*c.clearance+glm::normalize(side)*(1.25*keepOut);
            c.clearance = glm::length(exit);
            c.escape = exit/c.clearance;
        }
    }
    const double needed = std::max(0.,c.clearance-glm::dot(c.escape,drift));
    c.duration = 2*std::asinh(std::sqrt(needed*f.thrust*.5))/f.thrust;
    c.ramp = std::min(c.duration,.65*f.timeRate);
    c.duration += c.ramp;
    c.acceleration = f.thrust;
    f.gravity = false;
    f.seeded = false;
    f.pos = scene.camera.GetWorldPosition()-body.center;
    f.course = c;
    if (scene.camera.GetMode()!=CameraMode::FreeFly) scene.camera.SwitchToFreeFly();
    return "Warp autopilot to "+c.name;
}

const char* StepShip(FlightModel& flight, Scene& scene, const BlackHoleParams& body, double dt, const bool* keys,
                     double mouseDx, double mouseDy, double rollDir, bool brake, const DVec3* analogDir,
                     const universe::NearStarField* field)
{
    SyncNav(scene, body);
    const char* msg = nullptr;
    auto& course = flight.course;
    const bool manual = brake || keys[CameraKey_Forward] || keys[CameraKey_Back] || keys[CameraKey_Left] ||
        keys[CameraKey_Right] || keys[CameraKey_Up] || keys[CameraKey_Down] ||
        (analogDir && glm::length(*analogDir) > 1e-6);
    const bool relocated = course.Active() && scene.camera.GetWorldPosition() - body.center != flight.pos;
    if (course.Active() && (manual || relocated || flight.gravity || course.unitsPc != scene.nav.UnitsPerPc()))
    {
        course = {};
        msg = "Autopilot disengaged";
    }
    const bool guided = course.Active();
    const auto previous=flight.local.id;
    flight.local=localflight::Select(scene.nav,body,field,previous);
    if (previous!=flight.local.id) flight.bound=false;
    flight.throttleScale=flight.adaptive && !guided ?
        localflight::Authority(flight.local,flight.mom,flight.thrust,flight.timeRate) : 1.;
    if (guided)
    {
        if (course.Warping()) warp::Step(flight,scene.camera,dt);
        else
        {
            warp::Point(flight,scene.camera,course.direction,dt);
            AdvanceCourse(flight, dt);
        }
        if (!course.Active()) msg = "Autopilot arrived. Ship at rest.";
    }
    else if (flight.Update(scene.camera, body, dt, keys, mouseDx, mouseDy, rollDir, brake, analogDir))
        msg = "The ship reached the horizon. Gravity on the ship is now off.";
    if (flight.lastReset)                       // FlightModel logs it
        msg = "The ship's state became non-finite and was reset";
    // Apply the displacement to the exact tiered position, and let the camera follow it.
    scene.nav.Move(flight.lastMove);
    flight.local.radial+=flight.lastMove;
    flight.bound=!guided && localflight::Orbit(flight);
    scene.camera.SetPosition(body.center + scene.nav.HoleRelative());
    // The ship keeps its own unrounded position; the camera only shows it. Remember where the
    // camera was left, so the next frame knows the ship was not moved by something else.
    flight.pos = scene.camera.GetWorldPosition() - body.center;
    if (guided)
    {
        flight.u = physics::FlatShipFourVelocity(scene.nav.HoleRelative(), flight.mom, body.mass, body.spin);
        if (!course.Active()) course = {};
    }
    return msg;
}

void RestartShipAt(FlightModel& flight, Scene& scene, const DVec3& rel)
{
    flight.Stop();
    scene.nav.Place(rel);
}

std::string FlyToStar(FlightModel& flight, Scene& scene, const BlackHoleParams& body, const universe::NearStarInfo& star)
{
    const double standoffPc = StandoffPc(star);
    const DVec3 dir = star.rel / std::max(star.distPc, 1e-30);
    const double travelPc = std::max(star.distPc - standoffPc, 0.0);
    const DVec3 pos = body.center + scene.nav.HoleRelative() + dir * (travelPc * scene.nav.UnitsPerPc());
    flight.Stop();
    scene.camera.SetLook(pos, std::atan2(dir.y, dir.x), std::asin(std::clamp(dir.z, -1.0, 1.0)), 0.0);
    return "Flying to " + universe::StarDesignation(star.id);
}

} // namespace bhr
