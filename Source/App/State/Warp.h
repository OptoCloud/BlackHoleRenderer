#pragma once

#include "App/FlightModel.h"
#include "Physics/Ship.h"
#include <algorithm>
#include <cmath>

namespace bhr::warp {

using Stage = StarCourse::Stage;

// Rate servo in local yaw/pitch/roll. The nose can pass through the target
// while the jets are still arresting a turn. Never clip rotation to the error.
inline bool Point(FlightModel& f, Camera& camera, DVec3 target, double dt)
{
    if (glm::length(target) < 1e-15) return true;
    const DVec3 d = glm::normalize(target);
    const double torque = std::min(1.0,double(f.turn));
    const int steps = std::clamp(int(std::ceil(dt*90)),1,900);
    const double h = dt/steps;
    double angle = 0;
    for (int i=0; i<steps; ++i)
    {
        DVec3 front, right, up;
        camera.GetBasis(front,right,up);
        const double x = glm::dot(d,right), y = glm::dot(d,up);
        const double lateral = std::hypot(x,y);
        angle = std::atan2(lateral,glm::dot(d,front));
        const DVec3 axis = lateral>1e-10 ? DVec3(x,y,0)/lateral : DVec3(1,0,0);
        const double rate = std::min({0.56, std::sqrt(1.6*torque*angle), 2.4*angle});
        const DVec3 demand = (axis*rate-f.spin)*5.;
        const double scale = std::max(torque,glm::length(demand));
        const DVec3 change = demand*(h*torque/std::max(scale,1e-15));
        const DVec3 turn = (f.spin+change*.5)*h;
        camera.RotateLocal(turn.x,turn.y,turn.z);
        f.spin += change;
        f.course.power = glm::length(demand)/std::max(scale,1e-15);
    }
    if (f.course.stage == Stage::Align)
        return angle < 0.012 && glm::length(f.spin) < 0.035;
    return angle < 0.002 && glm::length(f.spin) < 0.005;
}

// Integrated throttle of a symmetric trapezoid. Each ramp replaces half
// its duration of full thrust, preserving the planned rapidity increment.
inline double BurnIntegral(double t, double duration, double ramp)
{
    if (ramp<=0) return t;
    if (t<ramp) return .5*t*t/ramp;
    const double left = duration-t;
    if (left<ramp) return duration-ramp-.5*left*left/ramp;
    return t-.5*ramp;
}

// Solve the two halves of the transfer from the actual entry vector and
// the velocity needed for one continuous retro burn at the destination.
// A linear proper-velocity ramp integrates to the mean of its endpoints.
// Only the excess above the drive speed limit goes into field displacement.
inline void PlanTransit(FlightModel& f)
{
    auto& c = f.course;
    const DVec3 delta = c.target - c.arrival;
    const double distance = glm::length(delta);
    c.entry = f.mom;
    c.acceleration = f.thrust;
    const double trim = std::max(0.,glm::length(c.arrival)-c.standoff);
    const double work = c.acceleration*trim;
    c.exit = glm::normalize(c.arrival)*std::sqrt(work*(work+2));
    // Pace the field in pilot seconds, then solve both ramps in ship time.
    c.duration = f.timeRate*(3. + 2.*distance/(distance+0.01*c.unitsPc));
    const DVec3 required = delta*(2/c.duration)-(c.entry+c.exit)*0.5;
    c.peak = required*std::min(1.,std::sinh(4.2)/std::max(1e-30,glm::length(required)));
    c.field = required-c.peak;
    c.clock = 0;
    c.stage = Stage::Transit;
}

// Evaluate a ramp at both ends of the step. The field rises and falls
// with drive power and never contributes to local momentum on disengage.
inline void Transit(FlightModel& f, double tau)
{
    auto& c = f.course;
    const double half = c.duration*.5;
    const double end = std::min(c.clock+tau,c.duration);
    while (c.clock < end)
    {
        const bool retro = c.clock >= half;
        const double next = retro ? end : std::min(end,half);
        const double w0 = retro ? (c.duration-c.clock)/half : c.clock/half;
        const double w1 = retro ? (c.duration-next)/half : next/half;
        const DVec3 base = retro ? c.exit : c.entry;
        const DVec3 after = glm::mix(base,c.peak,w1);
        f.lastMove += ((f.mom+after)+c.field*(w0+w1))*(.5*(next-c.clock));
        f.mom = after;
        c.clock = next;
        c.action = retro ? "WARP BRAKE" : "WARP BOOST";
        c.power = w1;
    }
    if (end == c.duration) c.stage = Stage::Approach;
}

// Keep the destination just off the nose on the side of the departure
// vector. Fade in the bias as the drive brakes, without moving the endpoint.
inline DVec3 ArrivalBearing(const StarCourse& c)
{
    const DVec3 axis = glm::normalize(c.arrival);
    DVec3 side = glm::cross(axis,c.escape);
    const double offset = .035+.025*glm::length(side);
    if (glm::length(side)<1e-6)
        side = glm::cross(axis,std::abs(axis.z)<.9 ? DVec3(0,0,1) : DVec3(1,0,0));
    const double t = std::clamp(2*c.clock/c.duration-1.,0.,1.);
    return c.target+glm::normalize(side)*(offset*t*t*(3-2*t)*glm::length(c.target));
}

inline void Step(FlightModel& f, Camera& camera, double dt)
{
    auto& c = f.course;
    f.lastMove = DVec3(0);
    f.lastReset = false;
    c.force = DVec3(0);
    c.power = 0;
    const double tau = dt*f.timeRate;
    switch (c.stage)
    {
    case Stage::Clear:
    {
        // A single outward burn. Do not counter it at the waypoint.
        const double t = std::min(tau,c.duration-c.clock);
        if (t>0) Point(f,camera,c.escape,dt);
        const double impulse = BurnIntegral(c.clock+t,c.duration,c.ramp)
                             - BurnIntegral(c.clock,c.duration,c.ramp);
        const double dw = impulse*c.acceleration;
        const DVec3 before = f.mom;
        f.mom = physics::FlatThrust(before,c.escape,dw);
        f.lastMove = (before+f.mom)*((dw>0 ? t*std::tanh(dw*.5)/dw : t*.5))+f.mom*(tau-t);
        c.force = c.escape;
        c.power = tau>0 ? impulse/tau : 0;
        c.action = t>0 ? "CLEAR BURN" : "COAST";
        c.clock += t;
        if (c.clock >= c.duration) c.stage = Stage::Align;
        break;
    }
    case Stage::Align:
        c.action = "RCS ALIGN";
        f.lastMove = f.mom*tau;
        if (Point(f,camera,c.target-c.arrival-f.mom*(1.5*f.timeRate+tau),dt))
        {
            c.stage = Stage::Charge;
            c.clock = 0;
        }
        break;
    case Stage::Charge:
        Point(f,camera,c.target-c.arrival-f.mom*(std::max(0.,1.5-c.clock)*f.timeRate),dt);
        c.action = "CHARGING";
        f.lastMove = f.mom*tau;
        c.clock += dt;
        c.power = std::min(1.,c.clock/1.5);
        break;
    case Stage::Transit:
        Point(f,camera,ArrivalBearing(c),dt);
        Transit(f,tau);
        break;
    case Stage::Approach:
    {
        c.action = "RETRO";
        Point(f,camera,ArrivalBearing(c),dt);
        const double w = std::asinh(glm::length(f.mom));
        const double dw = std::min(w,c.acceleration*tau);
        c.force = -glm::normalize(c.arrival);
        c.power = tau>0 ? dw/(c.acceleration*tau) : 0;
        const DVec3 before = f.mom;
        f.mom = physics::FlatBrake(before,dw);
        f.lastMove = (before+f.mom)*(std::tanh(dw*.5)/c.acceleration);
        if (dw == w) c.stage = Stage::Settle;
        break;
    }
    case Stage::Settle:
        c.action = "STABILIZE";
        if (Point(f,camera,ArrivalBearing(c),dt)) c.phase = StarCourse::Phase::Manual;
        break;
    }
    c.target -= f.lastMove;
    if (c.stage == Stage::Charge && c.clock >= 1.5) PlanTransit(f);
}

} // namespace bhr::warp
