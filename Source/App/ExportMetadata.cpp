// The observer, ship, forces and time blocks of the saved-EXR metadata (App/ExportMetadata.h).

#include "App/ExportMetadata.h"

#include "App/FlightModel.h"
#include "App/Timeline.h"
#include "BlackHole/BlackHoleParams.h"
#include "Physics/KerrSchild.h"
#include "Physics/Ship.h"
#include "Physics/Tetrad.h"
#include "View/Camera.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace bhr {

namespace {

using nlohmann::json;

json Vec(const DVec3& v) { return json::array({v.x, v.y, v.z}); }
json Four(const DVec4& u) { return {{"t", u[0]}, {"x", u[1]}, {"y", u[2]}, {"z", u[3]}}; }

// ln of the Boyer-Lindquist lapse, alpha^2 = Delta Sigma / A; NaN where Delta <= 0.
double LogLapse(const DVec3& rel, double M, double a)
{
    const double r  = physics::KerrRadius<double>(rel, a);
    const double ct = r > 0.0 ? rel.z / r : 0.0;
    const double r2 = r * r, a2 = a * a;
    const double delta = r2 - 2.0 * M * r + a2;
    const double sigma = r2 + a2 * ct * ct;
    const double ra = r2 + a2;
    const double A = ra * ra - a2 * delta * (1.0 - ct * ct);
    if (!(delta > 0.0) || !(sigma > 0.0) || !(A > 0.0)) return std::nan("");
    return 0.5 * std::log(delta * sigma / A);
}

// TetradKS.hlsl CameraVelocityKS: complete the supplied spatial 4-velocity with its time
// component (g(u, u) = -1 in Kerr-Schild form g = eta + f l l).
DVec4 CompleteVelocity(const physics::KSDataT<double>& k, const DVec4& camVel, const DMat4& g)
{
    const DVec3 us(camVel[1], camVel[2], camVel[3]);
    const double lu = k.l_up[1] * us.x + k.l_up[2] * us.y + k.l_up[3] * us.z;
    const double A = 1.0 - k.f, B = k.f * lu, C = glm::dot(us, us) + k.f * lu * lu + 1.0;
    if (A > 1e-9)
    {
        const double sD = std::sqrt(B * B + A * C);
        return {B >= 0.0 ? (B + sD) / A : C / (sD - B), us.x, us.y, us.z};
    }
    const double vv = physics::Dot<double>(g, camVel, camVel);
    return vv < 0.0 ? camVel / std::sqrt(-vv) : DVec4(0.0);
}

DVec4 Normalised(const DMat4& g, const DVec4& u, const DVec4& fallback)
{
    const double uu = physics::Dot<double>(g, u, u);
    return (uu < 0.0 && u[0] > 0.0) ? u / std::sqrt(-uu) : fallback;
}

void SpeedAgainst(json& out, const DMat4& g, const DVec4& u, const DVec4& ref)
{
    const double gamma = std::max(1.0, -physics::Dot<double>(g, u, ref));
    const double v = std::sqrt(std::max(0.0, 1.0 - 1.0 / (gamma * gamma)));
    out["speed"] = v;
    out["speedDeficit"] = 1.0 / (gamma * gamma * (1.0 + v));  // 1 - v without cancellation
    out["gamma"] = gamma;
}

} // namespace

HoverGravity HoverAcceleration(const DVec3& rel, double M, double a)
{
    HoverGravity h;
    const double r = physics::KerrRadius<double>(rel, a);
    const double step = 1e-5 * std::max(r, M > 0.0 ? M : 1.0);
    std::array<double, 3> grad{};
    for (int i = 0; i < 3; ++i)
    {
        DVec3 p = rel, m = rel;
        p[i] += step;
        m[i] -= step;
        const double lp = LogLapse(p, M, a), lm = LogLapse(m, M, a);
        if (!std::isfinite(lp) || !std::isfinite(lm)) return h;
        grad[static_cast<std::size_t>(i)] = (lp - lm) / (2.0 * step);
    }
    const DMat4 gi = physics::InverseMetric<double>(rel, M, a);
    const DVec4 aDn(0.0, grad[0], grad[1], grad[2]);
    const DVec4 aUp = physics::Raise<double>(gi, aDn);
    const double mag2 = aDn[1] * aUp[1] + aDn[2] * aUp[2] + aDn[3] * aUp[3];
    const DVec3 dir(aUp[1], aUp[2], aUp[3]);
    const double len = glm::length(dir);
    if (!(mag2 > 0.0) || !(len > 0.0)) return h;
    h.valid = true;
    h.magnitude = std::sqrt(mag2);
    h.direction = dir / len;
    return h;
}

DVec4 CameraObserver(const DVec3& rel, const BlackHoleParams& p)
{
    const double M = p.mass, a = p.spin;
    const DMat4 g = physics::Metric<double>(rel, M, a);
    const DVec4 uN = physics::ZamoObserver<double>(rel, M, a);
    DVec4 u = uN;
    const double hover = std::clamp(static_cast<double>(p.cameraHover), 0.0, 1.0);
    const double r = physics::KerrRadius<double>(rel, a);
    if (hover > 0.0 && r * r - 2.0 * M * r + a * a > 1e-9 * M * M)
        u = Normalised(g, uN + (physics::ShipHoverObserver(rel, M, a) - uN) * hover, uN);
    const double blend = static_cast<double>(ToGpu(p).diskLook3.z);  // 0 without a 4-velocity
    if (!(blend > 0.0)) return u;
    const DVec4 uV = CompleteVelocity(physics::EvalKS<double>(rel, M, a), p.cameraVel, g);
    if (!(uV[0] > 0.0)) return u;
    if (blend >= 1.0) return uV;
    return Normalised(g, u + (uV - u) * blend, u);
}

json ObserverMetadata(const Camera& camera, const BlackHoleParams& p, const FlightModel* flight,
                      const TimelineTelemetry* tm, double timelineTime)
{
    const double M = p.mass, a = p.spin;
    const DVec3 rel = camera.GetWorldPosition() - p.center;
    const double r = physics::KerrRadius<double>(rel, a);
    const bool outside = r * r - 2.0 * M * r + a * a > 0.0 && r > M;
    const DMat4 g = physics::Metric<double>(rel, M, a);
    const DVec4 u = CameraObserver(rel, p);

    json obs = {
        {"positionRel", Vec(rel)},
        {"kerrRadius", r},
        {"horizon", p.OuterHorizon()},
        {"u", Four(u)},
        {"source", flight ? "flight" : (tm && tm->hasU ? "timeline" : "camera")},
        {"hover", p.cameraHover},
        {"velocityBlend", ToGpu(p).diskLook3.z},
    };
    if (outside)
    {
        json vs;
        SpeedAgainst(vs, g, u, physics::ShipHoverObserver(rel, M, a));
        obs["relativeToHovering"] = vs;
    }
    json vn;
    SpeedAgainst(vn, g, u, physics::ZamoObserver<double>(rel, M, a));
    obs["relativeToSliceNormal"] = vn;

    json forces = json::object();
    const HoverGravity hg = HoverAcceleration(rel, M, a);
    if (hg.valid)
        forces["hoverGravity"] = {{"magnitude", hg.magnitude}, {"direction", Vec(hg.direction)}};
    if (tm)
    {
        if (std::isfinite(tm->properAccel_g)) forces["properAccel_g"] = tm->properAccel_g;
        if (std::isfinite(tm->thrust))        forces["thrust"] = tm->thrust;
        if (std::isfinite(tm->tidal_g))       forces["tidal_g"] = tm->tidal_g;
        if (glm::dot(tm->tidalAxis, tm->tidalAxis) > 0.0) forces["tidalAxis"] = Vec(tm->tidalAxis);
    }

    json time = {{"timeline", timelineTime}};
    json out = {{"observer", obs}, {"forces", forces}, {"time", time}};
    if (flight)
    {
        const DQuat q = camera.GetOrientation();
        json ship = {
            {"gravity", flight->gravity},
            {"stabilize", flight->stabilize},
            {"thrustSetting", flight->thrust},
            {"timeRate", flight->timeRate},
            {"spinRate", Vec(flight->spin)},
            {"orientation", {{"w", q.w}, {"x", q.x}, {"y", q.y}, {"z", q.z}}},
            {"properTime", flight->tau},
        };
        if (flight->gravity)
            ship["momentumCovariant"] = Four(flight->p);
        else
            ship["properVelocity"] = Vec(flight->mom);
        out["ship"] = ship;
        out["forces"]["freeFall"] = flight->gravity;  // between thrusts gravity exerts no felt force
        out["time"]["ship"] = flight->tau;
    }
    return out;
}

} // namespace bhr
