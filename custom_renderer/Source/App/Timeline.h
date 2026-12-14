#pragma once

#include "Utils/Math.h"
#include "BlackHole/BlackHoleParams.h"

#include <nlohmann/json_fwd.hpp>

#include <cstddef>
#include <limits>
#include <string>
#include <vector>

namespace bhr {

// --------------------------------------------------------------------------
// Timeline: camera + black-hole parameter keyframes for cinematic sequences.
//
// Pure CPU code (no Vulkan / ImGui / GLFW) so the unit tests can link it.
//
// Interpolation: cubic Hermite on the non-uniform key times (tangent at an interior
// key = (v[i+1]-v[i-1])/(t[i+1]-t[i-1]), zero at the first/last key = ease in/out),
// or linear when 'smooth' is off. Yaw is unwrapped along the keys first so it takes
// the short way across +-180 deg; pitch is clamped to +-89 deg afterwards.
// Animated params are clamped to their segment's [min,max] (no spline overshoot);
// bools, ints, stepSize and influenceMul are stepped (value of the segment's start key).
// The UI invariants (spin limit, ISCO floor, ...) are re-applied after evaluation.
// --------------------------------------------------------------------------
// Optional per-key physics telemetry from an external trajectory sim (one key per frame).
// JSON key "telemetry" (every field optional; missing scalars are NaN, a missing u has
// hasU = false, a missing tidalAxis is the zero vector):
//   u [ut,ux,uy,uz]      camera 4-velocity, contravariant Kerr-Schild, hole-relative, M=1 units
//   speedLocal           speed relative to the local ZAMO, fraction of c
//   gamma                Lorentz factor relative to the ZAMO
//   properAccel_g        proper acceleration felt (thrust), Earth g
//   tidal_g              max tidal acceleration difference across the subject, Earth g
//   tidalAxis [x,y,z]    world-space unit stretch axis (sign-free)
//   radiationFlux_Wm2    incident radiation flux on the subject, W/m^2
//   temperatureK         subject equilibrium/skin temperature, K
//   thrust               normalized thruster activity 0..1
// Interpolation (Evaluate): linear between the segment's two keys, only when BOTH carry
// telemetry (or the key is hit exactly). u is renormalized to g(u,u) = -1 with the KS metric
// at the interpolated camera position (falls back to the nearer key's u if the blend is not
// timelike); tidalAxis is sign-aligned to the first key, then renormalized.
struct TimelineTelemetry
{
    static constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
    bool   hasU = false;
    DVec4  u{0.0};
    double speedLocal        = kNaN;
    double gamma             = kNaN;
    double properAccel_g     = kNaN;
    double tidal_g           = kNaN;
    DVec3  tidalAxis{0.0};   // zero = none
    double radiationFlux_Wm2 = kNaN;
    double temperatureK      = kNaN;
    double thrust            = kNaN;
};

// Optional top-level "subject": {"sizeM": L, "name": "..."} (what the tidal numbers refer to).
struct TimelineSubject
{
    bool        valid = false;
    double      sizeM = TimelineTelemetry::kNaN;
    std::string name;
};

// The JSON forms written into the timeline file, and the same blocks in the saved-EXR
// metadata: only finite numbers are written (missing = absent).
nlohmann::json TelemetryToJson(const TimelineTelemetry& t);
nlohmann::json SubjectToJson(const TimelineSubject& s);

struct TimelineKey
{
    double t = 0;
    DVec3  pos{0};
    double yaw = 0, pitch = 0, roll = 0, fovY = 1.0471975511965976;
    BlackHoleParams params;
    bool   hasTelemetry = false;   // UI-captured keys have none
    TimelineTelemetry telemetry;
    std::string name;              // optional event name ("periapsis"), shown by the playback strip
};

struct TimelineSample
{
    DVec3  pos;
    double yaw, pitch, roll, fovY;
    BlackHoleParams params;        // params.cameraVel = telemetry u (or zero) whenever keys exist
    bool   hasTelemetry = false;
    TimelineTelemetry telemetry;
};

class Timeline
{
public:
    std::vector<TimelineKey> keys;   // kept sorted by t
    double fps = 30.0;
    bool   smooth = true;
    bool   animateParams = true;
    TimelineSubject subject;
    // The post grade that goes with this timeline (top-level "post": the PostSettingsToJson
    // object, effects, responses and events included), as JSON text; "" = none. Kept as text
    // so the timeline stays independent of PostProcessCore; PostProcessor --effects reads it.
    std::string postJson;

    // Insert sorted; replaces an existing key within 1e-6 s of k.t.
    void   AddKey(const TimelineKey& k);
    void   RemoveKey(size_t i);
    // Re-sort after editing a key's t.
    void   SortKeys();
    void   Clear();
    bool   Empty() const;
    // Last key time (0 if empty).
    double Duration() const;
    // floor(Duration*fps + 1e-9) + 1, 0 if empty.
    int    FrameCount() const;

    // 'current' is returned as the params when animateParams == false or there are no keys.
    TimelineSample Evaluate(double t, const BlackHoleParams& current) const;

    // JSON: {version:1, fps, smooth, animateParams, keys:[{t, pos:[x,y,z], yaw, pitch, roll, fovY,
    // params:{name: value...}, telemetry:{...} (optional)}], subject:{sizeM, name} (optional),
    // post:{...} (optional, postJson)}.
    // On load, fields missing from a key's params keep 'current'.
    // Load leaves the timeline unchanged on failure.
    bool   Save(const std::string& path, std::string& err) const;
    bool   Load(const std::string& path, const BlackHoleParams& current, std::string& err);

    // Clamp params to the same limits the UI enforces (|spin| <= 0.998 M, disk inner >= ISCO,
    // outer >= inner + 2, object/star distance floors).
    static void ApplyInvariants(BlackHoleParams& p);

    // One parameter set as JSON text (the same object a key's "params" holds), and
    // back. Fields missing from the text keep their value in p. Used by scenarios.
    static std::string ParamsToJsonText(const BlackHoleParams& p);
    static bool        ParamsFromJsonText(const std::string& text, BlackHoleParams& p);
};

} // namespace bhr
