#pragma once

// PostProcessCore/PostEffects.h - the post effect system (plan P8): per-frame drivers and
// their history, effect responses, one-time events, and ResolvePostFrame, which turns the
// authored settings plus one frame's drivers into the settings that frame is graded with.
// Data types: PostEffectTypes.h. Both backends (CPU reference, GPU chain) only ever see the
// resolved settings, so live preview, VR and export cannot drift.
//
// History is a pure function of the frame sequence: PostSequence::Step folds frames in order
// (running peak, time integral, event latches), and PostFrameInSequence(track, i) replays the
// track from frame 0, so any single frame of a sequence grades exactly as it does inside the
// sequence. A frame graded with no sequence (PostFrameAlone) estimates its history: peak =
// the value, integral = kPostAloneSeconds x the value (the old "dose = 8 x radiation" rule).

#include "PostProcessCore/PostProcessCore.h"

#include <nlohmann/json_fwd.hpp>

#include <array>
#include <cmath>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace bhr::post {

inline constexpr double kPostAloneSeconds = 8.0;

// --------------------------------------------------------------------------
// Names and the effect table (UI, JSON, CLI)
// --------------------------------------------------------------------------
std::string PostDriverName(uint8_t id);                       // "radiation", "tidal.peak", "radiation.int"
bool        PostDriverFromName(std::string_view name, uint8_t& id);   // also "dose", "tidalPeak", "tidalCA"
const char* PostDriverLabel(uint8_t id);                      // UI: "Radiation", "Tidal (peak)", ...

struct PostEffectInfo
{
    PostEffect  id;
    const char* key;        // JSON / CLI name
    const char* label;      // UI
    const char* group;      // UI group
    float       sliderMax;  // max-strength slider range [0, sliderMax]
    bool        logSlider;
    const char* tip;
};
const PostEffectInfo& PostEffectInfoOf(PostEffect e);
bool PostEffectFromName(std::string_view key, PostEffect& e);
// The authored enable switch and max strength of effect e (existing fields where they exist).
bool&  PostEffectEnable(PostProcessSettings& s, PostEffect e);
float& PostEffectMax(PostProcessSettings& s, PostEffect e);
const char* PostEventKey(PostEventKind k);     // "lensFracture"
const char* PostEventLabel(PostEventKind k);

// --------------------------------------------------------------------------
// One frame's raw inputs: the base driver values (Time is filled from the frame number) and
// the tidal axis on screen (needed to record the lens-crack axes).
// --------------------------------------------------------------------------
enum class PostAxis : uint8_t { Unknown = 0, Radial = 1, Screen = 2 };

struct PostDriverSample
{
    std::array<double, kPostDriverBases> v{};   // One and Time are ignored (1, frame time)
    PostAxis axis    = PostAxis::Unknown;
    double   axisRad = 0.0;                     // Screen: 0 = +x, counter-clockwise
    bool operator==(const PostDriverSample&) const = default;
};

// A whole sequence of samples (a drivers file).
struct PostDriverTrack
{
    double fps = 24.0;
    std::vector<PostDriverSample> frames;
};

// Every driver of one frame (value, peak, integral of each base).
struct PostDriverFrame
{
    std::array<float, kPostDriverCount> v{};
    PostAxis axis     = PostAxis::Unknown;
    double   axisRad  = 0.0;
    uint32_t frame    = 0;
    double   time     = 0.0;
    bool     sequence = false;   // history from a sequence (false: single-frame estimates)
    float operator[](uint8_t id) const { return id < kPostDriverCount ? v[id] : 0.0f; }
};

// A one-time event's latched state. Lens fracture: level = cracks open, axis[k] / axisDeg[k]
// = the screen tidal axis crack k formed under (kFractureAxisUnknown / kFractureAxisRadial
// sentinels, as PostProcessSettings::fractureAxis).
struct PostEventState
{
    bool     fired = false;
    uint32_t frame = 0;
    double   time  = 0.0;
    int      level = 0;
    std::array<float, 4> axis    = {kFractureAxisUnknown, kFractureAxisUnknown, kFractureAxisUnknown, kFractureAxisUnknown};
    std::array<float, 4> axisDeg = {0.0f, 0.0f, 0.0f, 0.0f};
    bool operator==(const PostEventState&) const = default;
};

struct PostFrameInput
{
    PostDriverFrame drivers;
    std::array<PostEventState, kPostEventCount> events{};
};

// The history accumulator: feed frames 0, 1, 2, ... in order.
class PostSequence
{
public:
    explicit PostSequence(double fps = 24.0) : m_fps(fps > 0.0 ? fps : 24.0) {}
    void Reset();
    PostFrameInput Step(const PostDriverSample& sample, const PostProcessSettings& authored);
    uint32_t Frames() const { return m_frame; }

private:
    double   m_fps;
    uint32_t m_frame = 0;
    std::array<double, kPostDriverBases> m_peak{}, m_int{};
    std::array<PostEventState, kPostEventCount> m_events{};
};

// Frame `frame` of a track (frames past the end repeat the last sample, as the finish
// scripts did), with its history replayed from frame 0.
PostFrameInput PostFrameInSequence(const PostDriverTrack& track, const PostProcessSettings& authored, uint32_t frame);

// A frame graded alone. `pin` (optional, kPostDriverCount entries, NaN = none) fixes driver
// values before the events are evaluated (PostProcessor --radiation-dose / --tidal-peak).
PostFrameInput PostFrameAlone(const PostDriverSample& sample, const PostProcessSettings& authored,
                              uint32_t frame = 0, double time = 0.0, const float* pin = nullptr);

// The response of one effect to one frame's drivers.
float EvalPostResponse(const PostResponse& r, const PostDriverFrame& d);

// The settings one frame is graded with: every effect strength = max * response, the
// camera-failure strengths and lens-crack state filled in, the tidal axis from the drivers.
PostProcessSettings ResolvePostFrame(const PostProcessSettings& authored, const PostFrameInput& in);

// --------------------------------------------------------------------------
// Telemetry -> drivers (shared by PostProcessor's EXR headers and the app's timeline)
// --------------------------------------------------------------------------
struct PostTelemetry
{
    static constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
    double flux_Wm2 = kNaN, tidal_g = kNaN, temperatureK = kNaN, properAccel_g = kNaN;
    double speedLocal = kNaN, thrust = kNaN;
    bool   hasAxis = false;  double tidalAxis[3] = {0, 0, 0};    // world, sign-free
    bool   hasBasis = false; double right[3] = {1, 0, 0}, up[3] = {0, 1, 0};   // camera basis
};
double PostLogStrength(double x, double x0, double x1);   // 0 at x0, 1 at x1, capped kPostDriverCap
double PostLinStrength(double x, double x0, double x1);
PostDriverSample PostSampleFromTelemetry(const PostTelemetry& t, const PostDriverMapping& m);
// The "telemetry" and "camera" blocks of a render's EXR header (Application metadata).
// False when the header has no telemetry block (the camera basis may still be read).
bool PostTelemetryFromHeader(const nlohmann::json& header, PostTelemetry& t);

// --------------------------------------------------------------------------
// Drivers files: {"version":1, "fps":24, "frames":[{"radiation":.., "tidal":.., "thermal":..,
// "gload":.., "speed":.., "thrust":.., "axis": radians | "radial"}, ...]} (absent = 0 /
// unknown axis). A bare array of frames also loads (timelines/flyby_stress.json, where
// "tidalCA" is the tidal driver).
// --------------------------------------------------------------------------
nlohmann::json PostDriverTrackToJson(const PostDriverTrack& t);
bool PostDriverTrackFromJson(const nlohmann::json& j, PostDriverTrack& t, std::string* err = nullptr);
// Overrides from an art-directed drivers file (same formats): every driver key present in
// art frame min(i, last) replaces frame i's value (the axis only if the art has one).
// False if `art` is not a drivers file.
bool MergePostDriverArt(PostDriverTrack& t, const nlohmann::json& art, std::string* err = nullptr);

} // namespace bhr::post
