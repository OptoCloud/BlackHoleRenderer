#include "App/Timeline.h"
#include "App/ScenarioIO.h"

#include "Physics/KerrSchild.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <exception>
#include <fstream>

namespace bhr {

namespace {

using json = nlohmann::json;

constexpr double kPitchLimit = 89.0 * PI / 180.0;
constexpr double kDefaultFovY = 1.0471975511965976;   // 60 deg

// --------------------------------------------------------------------------
// BlackHoleParams field table.
//
// EVERY member of BlackHoleParams must be covered here or in the two special cases
// below (center: DVec3, animated without clamping; objColor: float[3], animated +
// clamped; both saved as 3-element JSON arrays), otherwise it is only ever stepped and
// never saved. Current member list (BlackHoleParams.h):
//   center*, mass, spin, influenceMul, diskEnabled, diskInnerRadius, diskOuterRadius,
//   diskPeakTempK, diskEmission, diskContrast, diskOpacity, diskWinding, diskGapDepth,
//   photonRingGain, diskThickness, diskScattering, cameraHover, skyStarGain, skyGlowGain,
//   skyDustGain, skyNebulaGain, skyExposureEV, sunEnabled, sunAzimuthDeg,
//   sunElevationDeg, sunDiameterDeg, sunTempK, sunRadiance, starEnabled,
//   bhLog10SolarMass, starRadiusSolar, starTempK, starRadiance, starDistanceM,
//   starAzimuthDeg, starElevationDeg, objEnabled, objShape, objHalfSizeM, objDistanceM,
//   objAzimuthDeg, objElevationDeg, objSpinDeg, objTiltDeg, objColor*, diskDebug,
//   maxSteps, stepSize, ssaaSamples, skyProcedural, cameraVelocityBlend.
// Deliberately NOT here: cameraVel (runtime only, set from the sample's telemetry).
// --------------------------------------------------------------------------
enum class FieldKind { Double, Float, Int, Bool };

enum class FieldMode
{
    Animated,       // interpolated, clamped to the segment's [min,max]
    AnimatedAngle,  // degrees, unwrapped along the keys (short way round), then wrapped to [-180,180]
    Stepped         // value of the segment's start key
};

struct ParamField
{
    const char* name;
    FieldKind   kind;
    FieldMode   mode;
    double BlackHoleParams::* d;
    float  BlackHoleParams::* f;
    int    BlackHoleParams::* i;
    bool   BlackHoleParams::* b;
};

ParamField Fld(const char* name, double BlackHoleParams::* m, FieldMode mode)
{
    return ParamField{name, FieldKind::Double, mode, m, nullptr, nullptr, nullptr};
}

ParamField Fld(const char* name, float BlackHoleParams::* m, FieldMode mode)
{
    return ParamField{name, FieldKind::Float, mode, nullptr, m, nullptr, nullptr};
}

ParamField Fld(const char* name, int BlackHoleParams::* m)
{
    return ParamField{name, FieldKind::Int, FieldMode::Stepped, nullptr, nullptr, m, nullptr};
}

ParamField Fld(const char* name, bool BlackHoleParams::* m)
{
    return ParamField{name, FieldKind::Bool, FieldMode::Stepped, nullptr, nullptr, nullptr, m};
}

const std::vector<ParamField>& Fields()
{
    using P = BlackHoleParams;
    constexpr FieldMode A  = FieldMode::Animated;
    constexpr FieldMode AA = FieldMode::AnimatedAngle;
    constexpr FieldMode S  = FieldMode::Stepped;
    static const std::vector<ParamField> fields = {
        // Geometry / integrator
        Fld("mass",             &P::mass,             A),
        Fld("spin",             &P::spin,             A),
        Fld("influenceMul",     &P::influenceMul,     S),
        Fld("stepSize",         &P::stepSize,         S),
        Fld("maxSteps",         &P::maxSteps),
        Fld("ssaaSamples",      &P::ssaaSamples),
        Fld("skyProcedural",    &P::skyProcedural),
        Fld("diskDebug",        &P::diskDebug),
        // Disk
        Fld("diskEnabled",      &P::diskEnabled),
        Fld("diskDirection",    &P::diskDirection),
        Fld("diskInnerRadius",  &P::diskInnerRadius,  A),
        Fld("diskOuterRadius",  &P::diskOuterRadius,  A),
        Fld("diskPeakTempK",    &P::diskPeakTempK,    A),
        Fld("diskEmission",     &P::diskEmission,     A),
        Fld("diskContrast",     &P::diskContrast,     A),
        Fld("diskOpacity",      &P::diskOpacity,      A),
        Fld("diskWinding",      &P::diskWinding,      A),
        Fld("diskGapDepth",     &P::diskGapDepth,     A),
        Fld("photonRingGain",   &P::photonRingGain,   A),
        Fld("diskThickness",    &P::diskThickness,    A),
        Fld("diskScattering",   &P::diskScattering,   A),
        Fld("cameraHover",      &P::cameraHover,      A),
        Fld("cameraVelocityBlend", &P::cameraVelocityBlend, A),
        Fld("skyDoppler",       &P::skyDoppler,       A),
        // Sky
        Fld("skyStarGain",      &P::skyStarGain,      A),
        Fld("skyGlowGain",      &P::skyGlowGain,      A),
        Fld("skyDustGain",      &P::skyDustGain,      A),
        Fld("skyNebulaGain",    &P::skyNebulaGain,    A),
        Fld("skyExposureEV",    &P::skyExposureEV,    A),
        Fld("skyStarfield",     &P::skyStarfield),
        Fld("starfieldSeed",    &P::starfieldSeed),
        Fld("starfieldGlowGain", &P::starfieldGlowGain, A),
        Fld("starfieldDustGain", &P::starfieldDustGain, A),
        Fld("starfieldReach",   &P::starfieldReach,   S),
        Fld("starfieldPcX",     &P::starfieldPcX,     A),
        Fld("starfieldPcY",     &P::starfieldPcY,     A),
        Fld("starfieldPcZ",     &P::starfieldPcZ,     A),
        // Sun
        Fld("sunEnabled",       &P::sunEnabled),
        Fld("sunAzimuthDeg",    &P::sunAzimuthDeg,    AA),
        Fld("sunElevationDeg",  &P::sunElevationDeg,  A),
        Fld("sunDiameterDeg",   &P::sunDiameterDeg,   A),
        Fld("sunTempK",         &P::sunTempK,         A),
        Fld("sunRadiance",      &P::sunRadiance,      A),
        // Companion star
        Fld("starEnabled",      &P::starEnabled),
        Fld("bhLog10SolarMass", &P::bhLog10SolarMass, A),
        Fld("starRadiusSolar",  &P::starRadiusSolar,  A),
        Fld("starTempK",        &P::starTempK,        A),
        Fld("starRadiance",     &P::starRadiance,     A),
        Fld("starDistanceM",    &P::starDistanceM,    A),
        Fld("starAzimuthDeg",   &P::starAzimuthDeg,   AA),
        Fld("starElevationDeg", &P::starElevationDeg, A),
        // Scene object
        Fld("objEnabled",       &P::objEnabled),
        Fld("objShape",         &P::objShape),
        Fld("objHalfSizeM",     &P::objHalfSizeM,     A),
        Fld("objDistanceM",     &P::objDistanceM,     A),
        Fld("objAzimuthDeg",    &P::objAzimuthDeg,    AA),
        Fld("objElevationDeg",  &P::objElevationDeg,  A),
        Fld("objSpinDeg",       &P::objSpinDeg,       AA),
        Fld("objTiltDeg",       &P::objTiltDeg,       A),
    };
    return fields;
}

double GetNum(const ParamField& f, const BlackHoleParams& p)
{
    switch (f.kind) {
    case FieldKind::Double: return p.*(f.d);
    case FieldKind::Float:  return static_cast<double>(p.*(f.f));
    case FieldKind::Int:    return static_cast<double>(p.*(f.i));
    case FieldKind::Bool:   return (p.*(f.b)) ? 1.0 : 0.0;
    }
    return 0.0;
}

void SetNum(const ParamField& f, BlackHoleParams& p, double v)
{
    switch (f.kind) {
    case FieldKind::Double: p.*(f.d) = v; break;
    case FieldKind::Float:  p.*(f.f) = static_cast<float>(v); break;
    case FieldKind::Int:    p.*(f.i) = static_cast<int>(std::lround(v)); break;
    case FieldKind::Bool:   p.*(f.b) = v > 0.5; break;
    }
}

// --------------------------------------------------------------------------
// Interpolation
// --------------------------------------------------------------------------

// Segment [keys[i], keys[i+1]] and the normalized position u in [0,1] inside it.
// With a single key: i = 0, u = 0 (and there is no keys[1]).
struct Segment
{
    size_t i = 0;
    double u = 0.0;
};

Segment FindSegment(const std::vector<TimelineKey>& keys, double t)
{
    Segment s;
    const size_t n = keys.size();
    if (n < 2 || !(t > keys.front().t))   // also catches NaN
        return s;
    if (t >= keys.back().t) {
        s.i = n - 2;
        s.u = 1.0;
        return s;
    }
    // First key strictly after t: j in [1, n-1].
    auto it = std::upper_bound(keys.begin(), keys.end(), t,
                               [](double v, const TimelineKey& k) { return v < k.t; });
    const size_t j = static_cast<size_t>(it - keys.begin());
    s.i = j - 1;
    const double h = keys[j].t - keys[s.i].t;
    s.u = h > 0.0 ? std::clamp((t - keys[s.i].t) / h, 0.0, 1.0) : 1.0;
    return s;
}

// Cubic Hermite (or linear) of the per-key values v(k) over the segment. Exact at u = 0
// and u = 1 (keys are hit exactly).
template<class F>
double InterpValues(const std::vector<TimelineKey>& keys, const Segment& s, bool smooth, F v)
{
    const size_t n = keys.size();
    if (n < 2)
        return v(0);
    const size_t i0 = s.i, i1 = s.i + 1;
    const double v0 = v(i0), v1 = v(i1);
    const double u = s.u;
    if (!smooth)
        return (1.0 - u) * v0 + u * v1;

    // Tangent dv/dt at key k: central difference over the non-uniform grid, zero at
    // the first/last key (ease in/out). Scaled by the segment length for the
    // unit-interval Hermite basis.
    auto slope = [&](size_t k) -> double {
        if (k == 0 || k + 1 >= n)
            return 0.0;
        const double dt = keys[k + 1].t - keys[k - 1].t;
        return dt > 1e-12 ? (v(k + 1) - v(k - 1)) / dt : 0.0;
    };
    const double h  = keys[i1].t - keys[i0].t;
    const double m0 = slope(i0) * h;
    const double m1 = slope(i1) * h;

    const double u2 = u * u, u3 = u2 * u;
    const double h00 = 2.0 * u3 - 3.0 * u2 + 1.0;
    const double h10 = u3 - 2.0 * u2 + u;
    const double h01 = -2.0 * u3 + 3.0 * u2;
    const double h11 = u3 - u2;
    return h00 * v0 + h10 * m0 + h01 * v1 + h11 * m1;
}

// Interpolate and clamp to the segment's [min,max] (no overshoot).
template<class F>
double InterpClamped(const std::vector<TimelineKey>& keys, const Segment& s, bool smooth, F v)
{
    const double r = InterpValues(keys, s, smooth, v);
    if (keys.size() < 2)
        return r;
    const double v0 = v(s.i), v1 = v(s.i + 1);
    return std::clamp(r, std::min(v0, v1), std::max(v0, v1));
}

// Unwrap a periodic per-key value along the keys: each key adds the wrapped difference
// to the previous unwrapped value, so interpolation takes the short way round.
template<class F>
std::vector<double> Unwrap(const std::vector<TimelineKey>& keys, double period, F v)
{
    std::vector<double> out(keys.size());
    for (size_t k = 0; k < keys.size(); ++k) {
        if (k == 0)
            out[k] = v(0);
        else
            out[k] = out[k - 1] + std::remainder(v(k) - v(k - 1), period);
    }
    return out;
}

// --------------------------------------------------------------------------
// JSON helpers
// --------------------------------------------------------------------------

bool ReadNumber(const json& j, const char* name, double& out)
{
    auto it = j.find(name);
    if (it == j.end() || !it->is_number())
        return false;
    out = it->get<double>();
    return true;
}

bool ReadBool(const json& j, const char* name, bool& out)
{
    auto it = j.find(name);
    if (it == j.end())
        return false;
    if (it->is_boolean()) {
        out = it->get<bool>();
        return true;
    }
    if (it->is_number()) {
        out = it->get<double>() != 0.0;
        return true;
    }
    return false;
}

bool ReadVec3(const json& j, const char* name, double out[3])
{
    auto it = j.find(name);
    if (it == j.end() || !it->is_array() || it->size() != 3)
        return false;
    for (size_t c = 0; c < 3; ++c)
        if (!(*it)[c].is_number())
            return false;
    for (size_t c = 0; c < 3; ++c)
        out[c] = (*it)[c].get<double>();
    return true;
}

json ParamsToJson(const BlackHoleParams& p)
{
    json jp = json::object();
    for (const ParamField& f : Fields()) {
        switch (f.kind) {
        case FieldKind::Double: jp[f.name] = p.*(f.d); break;
        case FieldKind::Float:  jp[f.name] = p.*(f.f); break;
        case FieldKind::Int:    jp[f.name] = p.*(f.i); break;
        case FieldKind::Bool:   jp[f.name] = p.*(f.b); break;
        }
    }
    jp["center"]   = json::array({p.center.x, p.center.y, p.center.z});
    jp["objColor"] = json::array({p.objColor[0], p.objColor[1], p.objColor[2]});
    return jp;
}

// Fields missing from jp keep their value in p.
void ParamsFromJson(const json& jp, BlackHoleParams& p)
{
    for (const ParamField& f : Fields()) {
        if (f.kind == FieldKind::Bool) {
            bool b = false;
            if (ReadBool(jp, f.name, b))
                p.*(f.b) = b;
        } else {
            double v = 0.0;
            if (ReadNumber(jp, f.name, v))
                SetNum(f, p, v);
        }
    }
    double c[3];
    if (ReadVec3(jp, "center", c))
        p.center = DVec3(c[0], c[1], c[2]);
    if (ReadVec3(jp, "objColor", c))
        for (int k = 0; k < 3; ++k)
            p.objColor[k] = static_cast<float>(c[k]);
}

// --------------------------------------------------------------------------
// Telemetry
// --------------------------------------------------------------------------

// g(u,u) with the Kerr-Schild metric at the hole-relative position rel (M, a in world
// units; a 4-velocity is dimensionless, so it is the same in M=1 units).
double KSNorm(const DVec3& rel, double M, double a, const DVec4& u)
{
    const auto k = physics::EvalKS<double>(rel, M, a);
    const double eta = -u.x * u.x + u.y * u.y + u.z * u.z + u.w * u.w;
    const double lu  = k.l_dn.x * u.x + k.l_dn.y * u.y + k.l_dn.z * u.z + k.l_dn.w * u.w;
    return eta + k.f * lu * lu;
}

// Scale u to g(u,u) = -1, future-directed (u^t > 0). False if u is not timelike there.
bool NormalizeU(const DVec3& rel, double M, double a, DVec4& u)
{
    const double n = KSNorm(rel, M, a, u);
    if (!(n < 0.0) || !std::isfinite(n))
        return false;
    u /= std::sqrt(-n);
    if (u.x < 0.0)
        u = -u;
    return true;
}

// Missing (NaN) on either side stays missing.
double LerpNaN(double a, double b, double w)
{
    return (1.0 - w) * a + w * b;
}

TimelineTelemetry LerpTelemetry(const TimelineTelemetry& A, const TimelineTelemetry& B, double w,
                                const DVec3& rel, double M, double a)
{
    TimelineTelemetry o;
    o.speedLocal        = LerpNaN(A.speedLocal, B.speedLocal, w);
    o.gamma             = LerpNaN(A.gamma, B.gamma, w);
    o.properAccel_g     = LerpNaN(A.properAccel_g, B.properAccel_g, w);
    o.tidal_g           = LerpNaN(A.tidal_g, B.tidal_g, w);
    o.radiationFlux_Wm2 = LerpNaN(A.radiationFlux_Wm2, B.radiationFlux_Wm2, w);
    o.temperatureK      = LerpNaN(A.temperatureK, B.temperatureK, w);
    o.thrust            = LerpNaN(A.thrust, B.thrust, w);

    const double la = glm::length(A.tidalAxis), lb = glm::length(B.tidalAxis);
    if (la > 0.0 && lb > 0.0) {
        DVec3 bAx = B.tidalAxis / lb;
        if (glm::dot(A.tidalAxis, bAx) < 0.0)
            bAx = -bAx;   // a stretch axis has no sign: take the short way
        const DVec3 ax = (1.0 - w) * (A.tidalAxis / la) + w * bAx;
        const double l = glm::length(ax);
        o.tidalAxis = l > 1e-12 ? ax / l : (w < 0.5 ? A.tidalAxis / la : bAx);
    }

    if (A.hasU && B.hasU) {
        DVec4 u = (1.0 - w) * A.u + w * B.u;
        if (!NormalizeU(rel, M, a, u)) {
            u = w < 0.5 ? A.u : B.u;   // blend not timelike here: nearer key's u
            if (!NormalizeU(rel, M, a, u))
                return o;
        }
        o.u = u;
        o.hasU = true;
    }
    return o;
}

void PutNum(json& j, const char* name, double v)
{
    if (std::isfinite(v))
        j[name] = v;
}

} // namespace

// Also the "telemetry" block of the saved-EXR metadata (Application::ScreenshotMetadata).
json TelemetryToJson(const TimelineTelemetry& t)
{
    json j = json::object();
    if (t.hasU)
        j["u"] = json::array({t.u.x, t.u.y, t.u.z, t.u.w});
    PutNum(j, "speedLocal", t.speedLocal);
    PutNum(j, "gamma", t.gamma);
    PutNum(j, "properAccel_g", t.properAccel_g);
    PutNum(j, "tidal_g", t.tidal_g);
    if (glm::length(t.tidalAxis) > 0.0)
        j["tidalAxis"] = json::array({t.tidalAxis.x, t.tidalAxis.y, t.tidalAxis.z});
    PutNum(j, "radiationFlux_Wm2", t.radiationFlux_Wm2);
    PutNum(j, "temperatureK", t.temperatureK);
    PutNum(j, "thrust", t.thrust);
    return j;
}

json SubjectToJson(const TimelineSubject& s)
{
    json j = json::object();
    PutNum(j, "sizeM", s.sizeM);
    if (!s.name.empty())
        j["name"] = s.name;
    return j;
}

namespace {

TimelineTelemetry TelemetryFromJson(const json& j)
{
    TimelineTelemetry t;
    auto itU = j.find("u");
    if (itU != j.end() && itU->is_array() && itU->size() == 4) {
        bool ok = true;
        for (size_t c = 0; c < 4; ++c)
            ok = ok && (*itU)[c].is_number();
        if (ok) {
            const DVec4 u((*itU)[0].get<double>(), (*itU)[1].get<double>(), (*itU)[2].get<double>(),
                          (*itU)[3].get<double>());
            if (std::isfinite(u.x) && std::isfinite(u.y) && std::isfinite(u.z) && std::isfinite(u.w) && u.x > 0.0) {
                t.u = u;
                t.hasU = true;
            }
        }
    }
    ReadNumber(j, "speedLocal", t.speedLocal);
    ReadNumber(j, "gamma", t.gamma);
    ReadNumber(j, "properAccel_g", t.properAccel_g);
    ReadNumber(j, "tidal_g", t.tidal_g);
    double ax[3];
    if (ReadVec3(j, "tidalAxis", ax)) {
        const DVec3 v(ax[0], ax[1], ax[2]);
        const double l = glm::length(v);
        if (l > 0.0 && std::isfinite(l))
            t.tidalAxis = v / l;
    }
    ReadNumber(j, "radiationFlux_Wm2", t.radiationFlux_Wm2);
    ReadNumber(j, "temperatureK", t.temperatureK);
    ReadNumber(j, "thrust", t.thrust);
    return t;
}

// Telemetry of a sample (Timeline.h): linear between the segment's keys when both carry it,
// or the key itself when it is hit exactly; u renormalized with the metric of the evaluated
// hole at the evaluated camera position. Also sets out.params.cameraVel (zero without u).
void AttachTelemetry(const std::vector<TimelineKey>& keys, const Segment& seg, TimelineSample& out)
{
    out.hasTelemetry     = false;
    out.telemetry        = TimelineTelemetry{};
    out.params.cameraVel = DVec4(0.0);
    if (keys.empty())
        return;
    const bool   two = keys.size() >= 2;
    const double w   = two ? seg.u : 0.0;
    const TimelineKey& A = keys[seg.i];
    const TimelineKey& B = keys[two ? seg.i + 1 : seg.i];
    const bool useA = A.hasTelemetry && (B.hasTelemetry || w <= 0.0);
    const bool useB = B.hasTelemetry && (A.hasTelemetry || w >= 1.0);
    if (!useA && !useB)
        return;
    const BlackHoleParams& p = out.params;
    const DVec3 rel = out.pos - p.center;
    if (useA && useB)
        out.telemetry = LerpTelemetry(A.telemetry, B.telemetry, w, rel, p.mass, p.spin);
    else if (useA)
        out.telemetry = LerpTelemetry(A.telemetry, A.telemetry, 0.0, rel, p.mass, p.spin);
    else
        out.telemetry = LerpTelemetry(B.telemetry, B.telemetry, 0.0, rel, p.mass, p.spin);
    out.hasTelemetry = true;
    if (out.telemetry.hasU)
        out.params.cameraVel = out.telemetry.u;
}

} // namespace

// --------------------------------------------------------------------------
// Key management
// --------------------------------------------------------------------------

std::string Timeline::ParamsToJsonText(const BlackHoleParams& p)
{
    return ParamsToJson(p).dump();
}

bool Timeline::ParamsFromJsonText(const std::string& text, BlackHoleParams& p)
{
    const json j = json::parse(text, nullptr, /*allow_exceptions=*/false);
    if (!j.is_object())
        return false;
    ParamsFromJson(j, p);
    WarnLegacyStarfield(j, "parameter block");
    return true;
}

void Timeline::AddKey(const TimelineKey& k)
{
    for (TimelineKey& existing : keys) {
        if (std::abs(existing.t - k.t) < 1e-6) {
            existing = k;
            SortKeys();
            return;
        }
    }
    auto it = std::upper_bound(keys.begin(), keys.end(), k.t,
                               [](double v, const TimelineKey& key) { return v < key.t; });
    keys.insert(it, k);
}

void Timeline::RemoveKey(size_t i)
{
    if (i < keys.size())
        keys.erase(keys.begin() + static_cast<std::ptrdiff_t>(i));
}

void Timeline::SortKeys()
{
    std::stable_sort(keys.begin(), keys.end(),
                     [](const TimelineKey& a, const TimelineKey& b) { return a.t < b.t; });
}

void Timeline::Clear()
{
    keys.clear();
    subject = TimelineSubject{};
    postJson.clear();
}

bool Timeline::Empty() const
{
    return keys.empty();
}

double Timeline::Duration() const
{
    return keys.empty() ? 0.0 : keys.back().t;
}

int Timeline::FrameCount() const
{
    if (keys.empty())
        return 0;
    const double d = std::max(Duration(), 0.0);
    const double f = fps > 0.0 ? fps : 30.0;
    return static_cast<int>(std::floor(d * f + 1e-9)) + 1;
}

// --------------------------------------------------------------------------
// Invariants (same formulas as Application::DrawUI)
// --------------------------------------------------------------------------

void Timeline::ApplyInvariants(BlackHoleParams& p)
{
    if (p.mass > 0.0) {
        const double lim = 0.998 * p.mass;
        p.spin = std::clamp(p.spin, -lim, lim);
    }
    p.diskInnerRadius = std::max(p.diskInnerRadius, p.IscoRadius());
    p.diskOuterRadius = std::max(p.diskOuterRadius, p.diskInnerRadius + 2.0);
    if (p.mass > 0.0) {
        const double objMin = 1.5 * p.OuterHorizon() / p.mass + 1.8 * static_cast<double>(p.objHalfSizeM);
        p.objDistanceM = std::max(p.objDistanceM, static_cast<float>(objMin));
        p.starDistanceM = std::max(p.starDistanceM, static_cast<float>(p.StarMinDistanceM()));
    }
}

// --------------------------------------------------------------------------
// Evaluation
// --------------------------------------------------------------------------

TimelineSample Timeline::Evaluate(double t, const BlackHoleParams& current) const
{
    TimelineSample out{};
    out.pos    = DVec3(0.0);
    out.yaw    = 0.0;
    out.pitch  = 0.0;
    out.roll   = 0.0;
    out.fovY   = kDefaultFovY;
    out.params = current;
    if (keys.empty())
        return out;

    const Segment seg = FindSegment(keys, t);
    const bool sm = smooth;

    // ---- Camera ----
    for (int c = 0; c < 3; ++c)
        out.pos[c] = InterpValues(keys, seg, sm, [&](size_t k) { return keys[k].pos[c]; });

    const std::vector<double> yawUw = Unwrap(keys, TWO_PI, [&](size_t k) { return keys[k].yaw; });
    out.yaw = std::remainder(InterpValues(keys, seg, sm, [&](size_t k) { return yawUw[k]; }), TWO_PI);

    out.pitch = std::clamp(InterpValues(keys, seg, sm, [&](size_t k) { return keys[k].pitch; }),
                           -kPitchLimit, kPitchLimit);
    const std::vector<double> rollUw = Unwrap(keys, TWO_PI, [&](size_t k) { return keys[k].roll; });
    out.roll = std::remainder(InterpValues(keys, seg, sm, [&](size_t k) { return rollUw[k]; }), TWO_PI);
    out.fovY  = InterpClamped(keys, seg, sm, [&](size_t k) { return keys[k].fovY; });

    if (!animateParams) {
        AttachTelemetry(keys, seg, out);
        return out;
    }

    // ---- Params ----
    // Start from the segment's start key (stepped fields + anything not in the table);
    // the end key once the segment is finished so the last key is hit exactly.
    const size_t stepKey = (keys.size() >= 2 && seg.u >= 1.0) ? seg.i + 1 : seg.i;
    BlackHoleParams p = keys[stepKey].params;

    for (const ParamField& f : Fields()) {
        if (f.mode == FieldMode::Animated) {
            SetNum(f, p, InterpClamped(keys, seg, sm, [&](size_t k) { return GetNum(f, keys[k].params); }));
        } else if (f.mode == FieldMode::AnimatedAngle) {
            const std::vector<double> uw = Unwrap(keys, 360.0, [&](size_t k) { return GetNum(f, keys[k].params); });
            const double v = InterpClamped(keys, seg, sm, [&](size_t k) { return uw[k]; });
            SetNum(f, p, std::remainder(v, 360.0));
        }
    }
    for (int c = 0; c < 3; ++c) {
        // Hole position: plain spline like the camera, no clamping.
        p.center[c] = InterpValues(keys, seg, sm, [&](size_t k) { return keys[k].params.center[c]; });
        p.objColor[c] = static_cast<float>(InterpClamped(keys, seg, sm, [&](size_t k) {
            return static_cast<double>(keys[k].params.objColor[c]);
        }));
    }

    ApplyInvariants(p);
    out.params = p;
    AttachTelemetry(keys, seg, out);
    return out;
}

// --------------------------------------------------------------------------
// JSON
// --------------------------------------------------------------------------

bool Timeline::Save(const std::string& path, std::string& err) const
{
    try {
        json root = json::object();
        root["version"]       = 2;   // 2: skyStarfield ignored on load
        root["fps"]           = fps;
        root["smooth"]        = smooth;
        root["animateParams"] = animateParams;
        json arr = json::array();
        for (const TimelineKey& k : keys) {
            json jk = json::object();
            jk["t"]      = k.t;
            jk["pos"]    = json::array({k.pos.x, k.pos.y, k.pos.z});
            jk["yaw"]    = k.yaw;
            jk["pitch"]  = k.pitch;
            jk["roll"]   = k.roll;
            jk["fovY"]   = k.fovY;
            jk["params"] = ParamsToJson(k.params);
            if (!k.name.empty())
                jk["name"] = k.name;
            if (k.hasTelemetry)
                jk["telemetry"] = TelemetryToJson(k.telemetry);
            arr.push_back(std::move(jk));
        }
        root["keys"] = std::move(arr);
        if (subject.valid)
            root["subject"] = SubjectToJson(subject);
        if (!postJson.empty())
            root["post"] = json::parse(postJson);

        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out) {
            err = "cannot open '" + path + "' for writing";
            return false;
        }
        out << root.dump(2) << "\n";
        out.flush();
        if (!out) {
            err = "write failed: '" + path + "'";
            return false;
        }
    } catch (const std::exception& e) {
        err = e.what();
        return false;
    }
    return true;
}

bool Timeline::Load(const std::string& path, const BlackHoleParams& current, std::string& err)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        err = "cannot open '" + path + "'";
        return false;
    }
    try {
        const json root = json::parse(in);
        if (!root.is_object()) {
            err = "timeline JSON root is not an object";
            return false;
        }

        Timeline tmp;
        tmp.fps = fps;
        tmp.smooth = smooth;
        tmp.animateParams = animateParams;
        double fpsIn = 0.0;
        if (ReadNumber(root, "fps", fpsIn) && std::isfinite(fpsIn) && fpsIn > 0.0)
            tmp.fps = fpsIn;
        ReadBool(root, "smooth", tmp.smooth);
        ReadBool(root, "animateParams", tmp.animateParams);

        auto itKeys = root.find("keys");
        if (itKeys != root.end() && itKeys->is_array()) {
            for (const json& jk : *itKeys) {
                if (!jk.is_object())
                    continue;
                TimelineKey k;
                k.params = current;
                ReadNumber(jk, "t", k.t);
                double v[3];
                if (ReadVec3(jk, "pos", v))
                    k.pos = DVec3(v[0], v[1], v[2]);
                ReadNumber(jk, "yaw", k.yaw);
                ReadNumber(jk, "pitch", k.pitch);
                ReadNumber(jk, "roll", k.roll);
                ReadNumber(jk, "fovY", k.fovY);
                if (auto itP = jk.find("params"); itP != jk.end() && itP->is_object()) { ParamsFromJson(*itP, k.params); WarnLegacyStarfield(*itP, path); }
                k.params.cameraVel = DVec4(0.0);
                if (auto itN = jk.find("name"); itN != jk.end() && itN->is_string())
                    k.name = itN->get<std::string>();
                auto itT = jk.find("telemetry");
                if (itT != jk.end() && itT->is_object()) {
                    k.telemetry    = TelemetryFromJson(*itT);
                    k.hasTelemetry = true;
                }
                tmp.keys.push_back(k);
            }
        }
        tmp.SortKeys();

        auto itS = root.find("subject");
        if (itS != root.end() && itS->is_object()) {
            tmp.subject.valid = true;
            ReadNumber(*itS, "sizeM", tmp.subject.sizeM);
            auto itN = itS->find("name");
            if (itN != itS->end() && itN->is_string())
                tmp.subject.name = itN->get<std::string>();
        }

        if (auto itPost = root.find("post"); itPost != root.end() && itPost->is_object())
            tmp.postJson = itPost->dump();

        keys          = std::move(tmp.keys);
        subject       = std::move(tmp.subject);
        postJson      = std::move(tmp.postJson);
        fps           = tmp.fps;
        smooth        = tmp.smooth;
        animateParams = tmp.animateParams;
    } catch (const std::exception& e) {
        err = e.what();
        return false;
    }
    return true;
}

} // namespace bhr
