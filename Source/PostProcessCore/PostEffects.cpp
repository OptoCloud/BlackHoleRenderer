#include "PostProcessCore/PostEffects.h"

#include "PostProcessCore/LensCrack.h"   // kCrackCount, kCrackThreshold
#include "Utils/Format.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>

namespace bhr::post {

using json = nlohmann::json;

// --------------------------------------------------------------------------
// Names
// --------------------------------------------------------------------------
namespace {

constexpr std::array<const char*, kPostDriverBases> kBaseKey   = {"one", "radiation", "tidal", "thermal", "gload", "speed", "thrust", "time"};
constexpr std::array<const char*, kPostDriverBases> kBaseLabel = {"One (constant)", "Radiation", "Tidal", "Thermal", "G-load",
                                                                   "Speed", "Thrust", "Time"};
constexpr std::array<const char*, kPostDriverKinds> kKindSuffix = {"", ".peak", ".int"};

const std::array<PostEffectInfo, kPostEffectCount> kEffects = {{
    {PostEffect::Bloom,       "bloom",       "Bloom",              "Optics",         0.5f,  false,
     "Glare: the lens PSF halo (lens model) or the bright-pass pyramid. Max = bloom intensity."},
    {PostEffect::Diffraction, "diffraction", "Diffraction spikes", "Optics",         20.0f, true,
     "The aperture's diffraction pattern in the lens bloom and the flare starburst. Max = its strength."},
    {PostEffect::Flare,       "flare",       "Lens flare",         "Lens flare",     1.0f,  false,
     "Physically based flare (starburst + ghosts of the point lights). Max = flare intensity."},
    {PostEffect::Ghosts,      "ghosts",      "Ghosts",             "Lens flare",     2.0f,  false,
     "Inter-reflection ghosts between lens elements. Max = ghost strength."},
    {PostEffect::Anamorphic,  "anamorphic",  "Anamorphic streak",  "Lens flare",     4.0f,  false,
     "The horizontal blue streak of a cylindrical front element (0 = spherical lens)."},
    {PostEffect::LensDust,    "lensDust",    "Lens dust",          "Optics",         3.0f,  false,
     "Grains on the front element: a wide faint haze around bright things."},
    {PostEffect::LensSmudge,  "lensSmudge",  "Fingerprint smudge", "Optics",         3.0f,  false,
     "Fingerprint ridges on the front element: soft curved streaks of glare."},
    {PostEffect::LateralCA,   "lateralCA",   "Lateral CA (px)",    "Optics",         6.0f,  false,
     "Lateral colour: the R-B split at the frame corner, px per 1080 rows."},
    {PostEffect::Vignette,    "vignette",    "Vignetting",         "Optics",         1.0f,  false,
     "Natural cos^4 falloff toward the corners (1 = the full law)."},
    {PostEffect::Grain,       "grain",       "Film grain",         "Film and sensor", 0.3f, false,
     "Film grain in display space after the tone map. Max = grain strength."},
    {PostEffect::SensorNoise, "sensorNoise", "Sensor noise (ISO)", "Film and sensor", 64.0f, true,
     "Shot + read noise of a digital sensor. Max = ISO gain over base."},
    {PostEffect::TidalOptics, "tidalOptics", "Tidal optics",       "Camera failure", 2.0f,  false,
     "Tidal stress on the optics: chromatic stretch; camera style adds defocus and astigmatism along the tidal axis."},
    {PostEffect::Radiation,   "radiation",   "Radiation",          "Camera failure", 2.0f,  false,
     "Particle hits, hot pixels and tracks; readout and register upsets (held until a reset)."},
    {PostEffect::Thermal,     "thermal",     "Heat",               "Camera failure", 2.0f,  false,
     "A hot sensor: readout banding, flicker, dark current, noise, blooming and clipping."},
    {PostEffect::Link,        "link",        "Link / codec",       "Camera failure", 2.0f,  false,
     "Physical style only: lost and sheared lines, Bayer slips, lost H.264 slices, JPEG desync."},
    {PostEffect::DoseDamage,  "doseDamage",  "Dose damage",        "Camera failure", 4.0f,  false,
     "Permanent damage from the accumulated dose: hot, dead and stuck pixels, defect columns."},
    {PostEffect::LensCrack,   "lensCrack",   "Lens crack",         "Camera failure", 10.0f, false,
     "Camera style: the cracked lens (when: the Lens fracture event). Max = fragment shift scale."},
    {PostEffect::Vhs,         "vhs",         "VHS tape (wear)",    "Recording",      2.0f,  false,
     "The picture recorded to VHS and played back, simulated as signals (FM luma, colour-under chroma, "
     "heads, tape, servo, playback electronics). Max = tape and head wear (0 = off; 0.05 = a nearly fresh tape)."},
}};

int Idx(PostEffect e) { return static_cast<int>(e); }

} // namespace

std::string PostDriverName(uint8_t id)
{
    if (id >= kPostDriverCount) return "one";
    return std::string(kBaseKey[id / kPostDriverKinds]) + kKindSuffix[id % kPostDriverKinds];
}

bool PostDriverFromName(std::string_view name, uint8_t& id)
{
    if (name == "dose")      { id = kDriverDose; return true; }
    if (name == "tidalPeak") { id = kDriverTidalPeak; return true; }
    if (name == "tidalCA")   { id = kDriverTidal; return true; }
    for (int b = 0; b < kPostDriverBases; ++b)
        for (int k = 0; k < kPostDriverKinds; ++k)
            if (name == std::string(kBaseKey[b]) + kKindSuffix[k])
            {
                id = PostDriverId(static_cast<PostDriverBase>(b), static_cast<PostDriverKind>(k));
                return true;
            }
    return false;
}

const char* PostDriverLabel(uint8_t id)
{
    static std::array<std::string, kPostDriverCount> labels = [] {
        std::array<std::string, kPostDriverCount> l;
        constexpr std::array<const char*, kPostDriverKinds> kinds = {"", " (peak)", " (integral)"};
        for (int i = 0; i < kPostDriverCount; ++i)
            l[i] = std::string(kBaseLabel[i / kPostDriverKinds]) + kinds[i % kPostDriverKinds];
        l[kDriverDose] = "Radiation dose (integral)";
        return l;
    }();
    return id < kPostDriverCount ? labels[id].c_str() : "One (constant)";
}

const PostEffectInfo& PostEffectInfoOf(PostEffect e)
{
    return kEffects[std::clamp(Idx(e), 0, kPostEffectCount - 1)];
}

bool PostEffectFromName(std::string_view key, PostEffect& e)
{
    for (const PostEffectInfo& i : kEffects)
        if (key == i.key) { e = i.id; return true; }
    return false;
}

bool& PostEffectEnable(PostProcessSettings& s, PostEffect e)
{
    switch (e)
    {
    case PostEffect::Bloom:       return s.bloomEnable;
    case PostEffect::Diffraction: return s.diffractionEnable;
    case PostEffect::Flare:       return s.flareEnable;
    case PostEffect::Ghosts:      return s.ghostsEnable;
    case PostEffect::Anamorphic:  return s.anamorphicEnable;
    case PostEffect::LensDust:    return s.lensDustEnable;
    case PostEffect::LensSmudge:  return s.lensSmudgeEnable;
    case PostEffect::LateralCA:   return s.lateralCAEnable;
    case PostEffect::Vignette:    return s.vignetteEnable;
    case PostEffect::Grain:       return s.grainEnable;
    case PostEffect::SensorNoise: return s.sensorNoiseEnable;
    case PostEffect::TidalOptics: return s.tidalOpticsEnable;
    case PostEffect::Radiation:   return s.radiationEnable;
    case PostEffect::Thermal:     return s.thermalEnable;
    case PostEffect::Link:        return s.linkEnable;
    case PostEffect::DoseDamage:  return s.doseEnable;
    case PostEffect::Vhs:         return s.vhsEnable;
    case PostEffect::LensCrack:
    default:                      return s.crackEnable;
    }
}

float& PostEffectMax(PostProcessSettings& s, PostEffect e)
{
    switch (e)
    {
    case PostEffect::Bloom:       return s.bloomIntensity;
    case PostEffect::Diffraction: return s.diffractionStrength;
    case PostEffect::Flare:       return s.flareIntensity;
    case PostEffect::Ghosts:      return s.ghostStrength;
    case PostEffect::Anamorphic:  return s.anamorphicStreak;
    case PostEffect::LensDust:    return s.lensDust;
    case PostEffect::LensSmudge:  return s.lensSmudge;
    case PostEffect::LateralCA:   return s.lateralCA;
    case PostEffect::Vignette:    return s.vignette;
    case PostEffect::Grain:       return s.grainStrength;
    case PostEffect::SensorNoise: return s.sensorGain;
    case PostEffect::TidalOptics: return s.tidalOpticsMax;
    case PostEffect::Radiation:   return s.radiationMax;
    case PostEffect::Thermal:     return s.thermalMax;
    case PostEffect::Link:        return s.linkMax;
    case PostEffect::DoseDamage:  return s.doseMax;
    case PostEffect::Vhs:         return s.vhsWear;
    case PostEffect::LensCrack:
    default:                      return s.crackShear;
    }
}

const char* PostEventKey(PostEventKind k)   { (void)k; return "lensFracture"; }
const char* PostEventLabel(PostEventKind k) { (void)k; return "Lens fracture"; }

// --------------------------------------------------------------------------
// History and events
// --------------------------------------------------------------------------
namespace {

// The axis a crack records when it forms. Screen axes are kept at a millidegree, the
// resolution the older grading scripts recorded them at ('%.3f',
// parsed with strtof and converted in float), so a sequence graded either way
// cracks identically.
void RecordAxis(const PostDriverFrame& d, float& axis, float& deg)
{
    if (d.axis == PostAxis::Unknown) { axis = kFractureAxisUnknown; deg = 0.0f; return; }
    if (d.axis == PostAxis::Radial)  { axis = kFractureAxisRadial;  deg = 0.0f; return; }
    char buf[64];
    FormatTo(buf, "{:.3f}", d.axisRad * (180.0 / 3.141592653589793));
    deg  = std::strtof(buf, nullptr);
    axis = deg * 3.14159265358979f / 180.0f;
}

bool EventCondition(const PostEvent& ev, const PostDriverFrame& d)
{
    if (!ev.enable) return false;
    if (ev.trigger == PostTrigger::Time) return d.time >= static_cast<double>(ev.time);
    return d[ev.driver] > ev.threshold;
}

void UpdateEvent(PostEventKind kind, const PostEvent& ev, const PostDriverFrame& d, PostEventState& st)
{
    (void)kind;   // lens fracture is the only kind so far
    if (!st.fired && EventCondition(ev, d))
    {
        st.fired = true;
        st.frame = d.frame;
        st.time  = d.time;
    }
    if (!st.fired) return;
    int n = std::max(st.level, std::clamp(ev.initial, 0, kCrackCount));
    const float sev = d[ev.severity];
    while (n < kCrackCount && sev > kCrackThreshold[n]) ++n;
    for (int k = st.level; k < n; ++k)
        RecordAxis(d, st.axis[k], st.axisDeg[k]);
    st.level = n;
}

} // namespace

void PostSequence::Reset()
{
    m_frame = 0;
    m_peak.fill(0.0);
    m_int.fill(0.0);
    m_events = {};
}

PostFrameInput PostSequence::Step(const PostDriverSample& sample, const PostProcessSettings& authored)
{
    PostFrameInput in;
    PostDriverFrame& d = in.drivers;
    const double t = static_cast<double>(m_frame) / m_fps;
    for (int b = 0; b < kPostDriverBases; ++b)
    {
        double x = b == static_cast<int>(PostDriverBase::One)  ? 1.0
                 : b == static_cast<int>(PostDriverBase::Time) ? t
                 : sample.v[b];
        if (!std::isfinite(x)) x = 0.0;
        m_peak[b] = m_frame == 0 ? x : std::max(m_peak[b], x);
        m_int[b] += x / m_fps;
        const PostDriverBase base = static_cast<PostDriverBase>(b);
        d.v[PostDriverId(base, PostDriverKind::Value)]    = static_cast<float>(x);
        d.v[PostDriverId(base, PostDriverKind::Peak)]     = static_cast<float>(m_peak[b]);
        d.v[PostDriverId(base, PostDriverKind::Integral)] = static_cast<float>(m_int[b]);
    }
    d.axis     = sample.axis;
    d.axisRad  = sample.axisRad;
    d.frame    = m_frame;
    d.time     = t;
    d.sequence = true;
    for (int e = 0; e < kPostEventCount; ++e)
        UpdateEvent(static_cast<PostEventKind>(e), authored.events[e], d, m_events[e]);
    in.events = m_events;
    ++m_frame;
    return in;
}

PostFrameInput PostFrameInSequence(const PostDriverTrack& track, const PostProcessSettings& authored, uint32_t frame)
{
    PostSequence seq(track.fps);
    PostFrameInput in;
    const PostDriverSample none{};
    for (uint32_t i = 0; i <= frame; ++i)
    {
        const PostDriverSample& s = track.frames.empty() ? none
                                  : track.frames[std::min<size_t>(i, track.frames.size() - 1)];
        in = seq.Step(s, authored);
    }
    return in;
}

PostFrameInput PostFrameAlone(const PostDriverSample& sample, const PostProcessSettings& authored,
                              uint32_t frame, double time, const float* pin)
{
    PostFrameInput in;
    PostDriverFrame& d = in.drivers;
    for (int b = 0; b < kPostDriverBases; ++b)
    {
        double x = b == static_cast<int>(PostDriverBase::One)  ? 1.0
                 : b == static_cast<int>(PostDriverBase::Time) ? time
                 : sample.v[b];
        if (!std::isfinite(x)) x = 0.0;
        const PostDriverBase base = static_cast<PostDriverBase>(b);
        d.v[PostDriverId(base, PostDriverKind::Value)]    = static_cast<float>(x);
        d.v[PostDriverId(base, PostDriverKind::Peak)]     = static_cast<float>(x);
        d.v[PostDriverId(base, PostDriverKind::Integral)] = static_cast<float>(x * kPostAloneSeconds);
    }
    if (pin)
        for (int i = 0; i < kPostDriverCount; ++i)
            if (!std::isnan(pin[i]))
            {
                // A pinned peak never falls below this frame's value (the old CamTidalPeak rule).
                const bool peak = i % kPostDriverKinds == static_cast<int>(PostDriverKind::Peak);
                const float cur = d.v[i - i % kPostDriverKinds];
                d.v[i] = peak ? std::fmax(pin[i], cur) : pin[i];
            }
    d.axis     = sample.axis;
    d.axisRad  = sample.axisRad;
    d.frame    = frame;
    d.time     = time;
    d.sequence = false;
    for (int e = 0; e < kPostEventCount; ++e)
    {
        PostEventState& st = in.events[e];
        UpdateEvent(static_cast<PostEventKind>(e), authored.events[e], d, st);
        // Alone, nothing is known about when the cracks formed: they follow the current axis.
        for (float& a : st.axis) a = kFractureAxisUnknown;
    }
    return in;
}

float EvalPostResponse(const PostResponse& r, const PostDriverFrame& d)
{
    const int n = std::min<int>(r.count, kPostMaxTerms);
    if (n <= 0) return 0.0f;
    float acc = 0.0f;
    for (int i = 0; i < n; ++i)
    {
        const PostResponseTerm& t = r.term[i];
        float y = d[t.driver] - t.threshold;
        y = y > 0.0f ? y : 0.0f;
        if (t.exponent != 1.0f) y = std::pow(y, std::max(t.exponent, 0.01f));
        const float v = t.weight * y;
        if (i == 0)                               acc = v;
        else if (r.combine == PostCombine::Max)     acc = std::fmax(acc, v);
        else if (r.combine == PostCombine::Product) acc *= v;
        else                                        acc += v;
    }
    return std::isfinite(acc) ? acc : 0.0f;
}

PostProcessSettings ResolvePostFrame(const PostProcessSettings& a, const PostFrameInput& in)
{
    PostProcessSettings s = a;
    const PostDriverFrame& d = in.drivers;
    auto f = [&](PostEffect e) { return EvalPostResponse(a.fxResponse[Idx(e)], d); };
    // max * response, never negative. A response of exactly 1 returns max bit for bit.
    auto scaled = [](float max, float g) { const float v = max * g; return v > 0.0f ? v : 0.0f; };

    s.bloomIntensity      = scaled(a.bloomIntensity,      f(PostEffect::Bloom));
    s.diffractionStrength = scaled(a.diffractionStrength, f(PostEffect::Diffraction));
    s.flareIntensity      = scaled(a.flareIntensity,      f(PostEffect::Flare));
    s.ghostStrength       = scaled(a.ghostStrength,       f(PostEffect::Ghosts));
    s.anamorphicStreak    = a.anamorphicEnable ? scaled(a.anamorphicStreak, f(PostEffect::Anamorphic)) : 0.0f;
    s.lensDust            = scaled(a.lensDust,   f(PostEffect::LensDust));
    s.lensSmudge          = scaled(a.lensSmudge, f(PostEffect::LensSmudge));
    s.lateralCA           = a.lateralCAEnable ? scaled(a.lateralCA, f(PostEffect::LateralCA)) : 0.0f;
    s.vignette            = a.vignetteEnable  ? scaled(a.vignette,  f(PostEffect::Vignette))  : 0.0f;
    s.grainStrength       = scaled(a.grainStrength, f(PostEffect::Grain));
    s.sensorGain          = scaled(a.sensorGain,    f(PostEffect::SensorNoise));
    s.sensorNoiseEnable   = a.sensorNoiseEnable && s.sensorGain > 0.0f;

    s.stressTidalCA   = a.tidalOpticsEnable ? scaled(a.tidalOpticsMax, f(PostEffect::TidalOptics)) : 0.0f;
    s.stressRadiation = a.radiationEnable   ? scaled(a.radiationMax,   f(PostEffect::Radiation))   : 0.0f;
    s.stressThermal   = a.thermalEnable     ? scaled(a.thermalMax,     f(PostEffect::Thermal))     : 0.0f;
    s.stressLink      = a.linkEnable        ? scaled(a.linkMax,        f(PostEffect::Link))        : 0.0f;
    s.stressDose      = a.doseEnable        ? scaled(a.doseMax,        f(PostEffect::DoseDamage))  : 0.0f;
    s.stressTidalPeak = -1.0f;   // the cracks come from crackCount below
    s.vhsWear         = scaled(a.vhsWear, f(PostEffect::Vhs));

    // Lens crack: the fracture event decides when and how many; the effect how far they shift.
    const PostEventState& fr = in.events[static_cast<int>(PostEventKind::LensFracture)];
    s.crackShear = std::min(scaled(a.crackShear, f(PostEffect::LensCrack)), 10.0f);
    s.crackCount = a.crackEnable && fr.fired ? std::clamp(fr.level, 0, kCrackCount) : 0;
    for (int k = 0; k < 4; ++k)
        s.fractureAxis[k] = k < s.crackCount ? fr.axis[k] : kFractureAxisUnknown;

    // The tidal axis on screen this frame (else the authored one).
    if (d.axis == PostAxis::Screen)
    {
        s.tidalAxisEnable = true;
        s.tidalAxisAngle  = static_cast<float>(d.axisRad);
    }
    else if (d.axis == PostAxis::Radial)
        s.tidalAxisEnable = false;
    return s;
}

// --------------------------------------------------------------------------
// Telemetry
// --------------------------------------------------------------------------
double PostLogStrength(double x, double x0, double x1)
{
    if (!(x > x0) || !(x1 > x0) || !(x0 > 0.0)) return 0.0;
    return std::clamp(std::log10(x / x0) / std::log10(x1 / x0), 0.0, static_cast<double>(kPostDriverCap));
}

double PostLinStrength(double x, double x0, double x1)
{
    if (!std::isfinite(x) || !(x1 > x0)) return 0.0;
    return std::clamp((x - x0) / (x1 - x0), 0.0, static_cast<double>(kPostDriverCap));
}

PostDriverSample PostSampleFromTelemetry(const PostTelemetry& t, const PostDriverMapping& m)
{
    PostDriverSample s;
    auto set = [&](PostDriverBase b, double v) { s.v[static_cast<int>(b)] = v; };
    set(PostDriverBase::Radiation, PostLogStrength(t.flux_Wm2, m.fluxLo, m.fluxHi));
    set(PostDriverBase::Tidal,     PostLogStrength(t.tidal_g, m.tidalLo, m.tidalHi));
    set(PostDriverBase::Thermal,   PostLinStrength(t.temperatureK, m.tempLo, m.tempHi));
    set(PostDriverBase::GLoad,     PostLogStrength(t.properAccel_g, m.gloadLo, m.gloadHi));
    set(PostDriverBase::Speed,     std::isfinite(t.speedLocal) ? std::clamp(t.speedLocal, 0.0, 1.0) : 0.0);
    set(PostDriverBase::Thrust,    std::isfinite(t.thrust) ? std::clamp(t.thrust, 0.0, 1.0) : 0.0);
    if (t.hasAxis && t.hasBasis)
    {
        const double* ax = t.tidalAxis;
        const double sx = ax[0] * t.right[0] + ax[1] * t.right[1] + ax[2] * t.right[2];
        const double sy = ax[0] * t.up[0] + ax[1] * t.up[1] + ax[2] * t.up[2];
        const double al = std::sqrt(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
        if (al > 0.0 && std::sqrt(sx * sx + sy * sy) >= 0.2 * al)
        {
            s.axis    = PostAxis::Screen;
            s.axisRad = std::atan2(sy, sx);
        }
        else
            s.axis = PostAxis::Radial;   // along the view (or a zero axis, as the old flag read it): radial
    }
    return s;
}

bool PostTelemetryFromHeader(const json& j, PostTelemetry& t)
{
    auto num = [](const json& o, const char* k, double& out) {
        auto it = o.find(k);
        if (it == o.end() || !it->is_number()) return;
        const double v = it->get<double>();
        if (std::isfinite(v)) out = v;
    };
    auto vec3 = [](const json& o, const char* k, double out[3]) {
        auto it = o.find(k);
        if (it == o.end() || !it->is_array() || it->size() != 3) return false;
        for (int c = 0; c < 3; ++c)
            if (!(*it)[c].is_number()) return false;
        for (int c = 0; c < 3; ++c) out[c] = (*it)[c].get<double>();
        return true;
    };
    if (!j.is_object()) return false;
    if (auto c = j.find("camera"); c != j.end() && c->is_object())
        t.hasBasis = vec3(*c, "basisRight", t.right) && vec3(*c, "basisUp", t.up);
    auto it = j.find("telemetry");
    if (it == j.end() || !it->is_object()) return false;
    num(*it, "radiationFlux_Wm2", t.flux_Wm2);
    num(*it, "tidal_g", t.tidal_g);
    num(*it, "temperatureK", t.temperatureK);
    num(*it, "properAccel_g", t.properAccel_g);
    num(*it, "speedLocal", t.speedLocal);
    num(*it, "thrust", t.thrust);
    t.hasAxis = vec3(*it, "tidalAxis", t.tidalAxis);
    return true;
}

// --------------------------------------------------------------------------
// Drivers files
// --------------------------------------------------------------------------
namespace {

constexpr std::array kFileBases = {PostDriverBase::Radiation, PostDriverBase::Tidal, PostDriverBase::Thermal,
                                    PostDriverBase::GLoad, PostDriverBase::Speed, PostDriverBase::Thrust};

const json* FramesOf(const json& j, double* fps)
{
    if (j.is_array()) return &j;
    if (!j.is_object()) return nullptr;
    if (fps)
        if (auto f = j.find("fps"); f != j.end() && f->is_number() && f->get<double>() > 0.0)
            *fps = f->get<double>();
    auto it = j.find("frames");
    return it != j.end() && it->is_array() ? &*it : nullptr;
}

// Apply the keys present in one frame object; returns false if it is not an object.
bool ReadFrame(const json& o, PostDriverSample& s)
{
    if (!o.is_object()) return false;
    for (PostDriverBase b : kFileBases)
    {
        auto it = o.find(kBaseKey[static_cast<int>(b)]);
        if (b == PostDriverBase::Tidal && it == o.end()) it = o.find("tidalCA");
        if (it != o.end() && it->is_number()) s.v[static_cast<int>(b)] = it->get<double>();
    }
    if (auto a = o.find("axis"); a != o.end())
    {
        if (a->is_number())                                  { s.axis = PostAxis::Screen; s.axisRad = a->get<double>(); }
        else if (a->is_string() && *a == "radial")           s.axis = PostAxis::Radial;
        else if (a->is_null())                               s.axis = PostAxis::Unknown;
    }
    return true;
}

} // namespace

json PostDriverTrackToJson(const PostDriverTrack& t)
{
    json frames = json::array();
    for (const PostDriverSample& s : t.frames)
    {
        json o = json::object();
        for (PostDriverBase b : kFileBases)
            if (s.v[static_cast<int>(b)] != 0.0) o[kBaseKey[static_cast<int>(b)]] = s.v[static_cast<int>(b)];
        if (s.axis == PostAxis::Screen) o["axis"] = s.axisRad;
        else if (s.axis == PostAxis::Radial) o["axis"] = "radial";
        frames.push_back(std::move(o));
    }
    return json{{"version", 1}, {"fps", t.fps}, {"frames", std::move(frames)}};
}

bool PostDriverTrackFromJson(const json& j, PostDriverTrack& t, std::string* err)
{
    double fps = 24.0;
    const json* frames = FramesOf(j, &fps);
    if (!frames)
    {
        if (err) *err = "not a drivers file (expected {\"frames\": [...]} or an array of frames)";
        return false;
    }
    PostDriverTrack out;
    out.fps = fps;
    for (const json& o : *frames)
    {
        PostDriverSample s;
        if (!ReadFrame(o, s))
        {
            if (err) *err = "a drivers frame is not an object";
            return false;
        }
        out.frames.push_back(s);
    }
    t = std::move(out);
    return true;
}

bool MergePostDriverArt(PostDriverTrack& t, const json& art, std::string* err)
{
    const json* frames = FramesOf(art, nullptr);
    if (!frames)
    {
        if (err) *err = "not a drivers file";
        return false;
    }
    if (frames->empty()) return true;
    for (size_t i = 0; i < t.frames.size(); ++i)
        ReadFrame((*frames)[std::min(i, frames->size() - 1)], t.frames[i]);
    return true;
}

} // namespace bhr::post
