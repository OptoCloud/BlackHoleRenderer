#pragma once

// PostProcessCore/PostEffectTypes.h - the plain data of the post effect system:
// drivers, per-effect responses and one-time events. Only types and constants here, so
// PostProcessSettings can hold them by value; the logic (history, events, resolving a frame)
// is in PostEffects.h.
//
// The model, in one line per concept:
//   driver   a named per-frame input (radiation, tidal, thermal, g-load, speed, thrust, time,
//            and the constant "one"), each in three kinds: the value this frame, its running
//            peak and its time integral ("dose" = radiation.int). History kinds are computed
//            from the frame sequence (PostEffects.h), never stored in a frame.
//   response how an effect follows the drivers: up to kPostMaxTerms terms
//            weight * max(x - threshold, 0)^exponent, combined by sum, max or product.
//   effect   an existing post effect (bloom, grain, radiation hits, lens crack, ...): enable,
//            a max strength slider and a response; strength = max * response(drivers).
//   event    a one-time effect (lens fracture): fires at a time or when a driver first
//            exceeds a threshold, and its state (crack count, the axis each crack formed
//            under) persists from then on.
// A node graph (a possible later editor) would be the same data seen as nodes: driver nodes -> curve nodes
// (one per term) -> a combine node -> the effect's strength input; events are latch nodes.

#include <array>
#include <cstdint>

namespace bhr::post {

// --------------------------------------------------------------------------
// Drivers
// --------------------------------------------------------------------------
enum class PostDriverBase : uint8_t
{
    One = 0,     // constant 1 (a static effect)
    Radiation,   // normalized radiation strength (0 = harmless, 1 = severe; ~1.5 cap from telemetry)
    Tidal,       // normalized tidal strength (the camera-style optics; lens fracture)
    Thermal,     // normalized sensor heat
    GLoad,       // normalized proper acceleration felt (thrust g-load)
    Speed,       // speed relative to the local ZAMO, fraction of c
    Thrust,      // thruster activity 0..1
    Time,        // seconds since the first frame
    Count
};
enum class PostDriverKind : uint8_t { Value = 0, Peak = 1, Integral = 2, Count };

inline constexpr int kPostDriverBases = static_cast<int>(PostDriverBase::Count);
inline constexpr int kPostDriverKinds = static_cast<int>(PostDriverKind::Count);
inline constexpr int kPostDriverCount = kPostDriverBases * kPostDriverKinds;

constexpr uint8_t PostDriverId(PostDriverBase b, PostDriverKind k = PostDriverKind::Value)
{
    return static_cast<uint8_t>(static_cast<int>(b) * kPostDriverKinds + static_cast<int>(k));
}
inline constexpr uint8_t kDriverOne        = PostDriverId(PostDriverBase::One);
inline constexpr uint8_t kDriverRadiation  = PostDriverId(PostDriverBase::Radiation);
inline constexpr uint8_t kDriverTidal      = PostDriverId(PostDriverBase::Tidal);
inline constexpr uint8_t kDriverThermal    = PostDriverId(PostDriverBase::Thermal);
inline constexpr uint8_t kDriverDose       = PostDriverId(PostDriverBase::Radiation, PostDriverKind::Integral);
inline constexpr uint8_t kDriverTidalPeak  = PostDriverId(PostDriverBase::Tidal, PostDriverKind::Peak);
inline constexpr uint8_t kDriverTime       = PostDriverId(PostDriverBase::Time);

// Telemetry -> normalized driver ranges (the --stress-from-metadata mapping, now shared by
// PostProcessor and the app): radiation and tidal are log maps 0 at lo .. 1 at hi, thermal
// and g-load linear / log as noted; all saturate at kPostDriverCap.
inline constexpr float kPostDriverCap = 1.5f;
struct PostDriverMapping
{
    double fluxLo  = 1361.0, fluxHi  = 1e7;     // W/m2, log: solar constant at Earth .. ~7000 suns
    double tidalLo = 0.01,   tidalHi = 10.0;    // Earth g, log: barely measurable .. severe
    double tempLo  = 330.0,  tempHi  = 500.0;   // K, linear: hot electronics .. solder failing
    double gloadLo = 1.0,    gloadHi = 100.0;   // Earth g, log: 1 g .. crushing
    bool operator==(const PostDriverMapping&) const = default;
};

// --------------------------------------------------------------------------
// Responses
// --------------------------------------------------------------------------
inline constexpr int kPostMaxTerms = 4;
enum class PostCombine : uint8_t { Sum = 0, Max = 1, Product = 2 };

struct PostResponseTerm
{
    uint8_t driver    = kDriverOne;
    float   weight    = 1.0f;   // gain (negative = the effect weakens as the driver grows)
    float   threshold = 0.0f;   // below it the term is 0
    float   exponent  = 1.0f;   // curve shape: < 1 eases in fast, > 1 holds back then rises
    bool operator==(const PostResponseTerm&) const = default;
};

struct PostResponse
{
    PostCombine combine = PostCombine::Sum;
    uint8_t     count   = 1;      // terms in use (0 = the response is 0: the effect stays off)
    std::array<PostResponseTerm, kPostMaxTerms> term{};
    bool operator==(const PostResponse&) const = default;
};

constexpr PostResponse PostResponseOf(uint8_t driver)
{
    PostResponse r;
    r.term[0].driver = driver;
    return r;
}

// --------------------------------------------------------------------------
// Effects (one entry per effect group)
// --------------------------------------------------------------------------
enum class PostEffect : uint8_t
{
    Bloom = 0,      // bloomEnable / bloomIntensity
    Diffraction,    // diffractionEnable / diffractionStrength (lens bloom spikes, flare starburst)
    Flare,          // flareEnable / flareIntensity
    Ghosts,         // ghostsEnable / ghostStrength
    Anamorphic,     // anamorphicEnable / anamorphicStreak
    LensDust,       // lensDustEnable / lensDust
    LensSmudge,     // lensSmudgeEnable / lensSmudge
    LateralCA,      // lateralCAEnable / lateralCA (px)
    Vignette,       // vignetteEnable / vignette
    Grain,          // grainEnable / grainStrength
    SensorNoise,    // sensorNoiseEnable / sensorGain (ISO)
    TidalOptics,    // tidalOpticsEnable / tidalOpticsMax -> stressTidalCA (defocus, astigmatism, tidal CA)
    Radiation,      // radiationEnable / radiationMax -> stressRadiation (hits, readout and register upsets)
    Thermal,        // thermalEnable / thermalMax -> stressThermal (heat: banding, dark current, noise, ...)
    Link,           // linkEnable / linkMax -> stressLink (physical style: transport + codec failures)
    DoseDamage,     // doseEnable / doseMax -> stressDose (permanent sensor damage)
    LensCrack,      // crackEnable / crackShear (how far the fragments shift); WHEN: the fracture event
    Vhs,            // vhsEnable / vhsWear (the VHS record/playback chain, last in the chain)
    Count
};
inline constexpr int kPostEffectCount = static_cast<int>(PostEffect::Count);

// The responses every effect starts with: static effects follow "one" (strength = max, the
// grade before the effect system), the failure effects follow their own driver with max 1
// (the strength is the driver, exactly what the legacy --radiation/--tidal-ca/--thermal
// flags set), the
// link follows thermal (the old stressLink < 0 rule) and dose damage follows radiation.int.
constexpr std::array<PostResponse, kPostEffectCount> DefaultPostResponses()
{
    // Every element assigned explicitly: GCC 13 constant-evaluates `std::array<..> r{}` of
    // this aggregate wrong (the last elements come out zero instead of taking the member
    // initialisers), which broke the defaults on Linux only.
    std::array<PostResponse, kPostEffectCount> r;
    for (PostResponse& e : r) e = PostResponse{};
    r[static_cast<int>(PostEffect::TidalOptics)] = PostResponseOf(kDriverTidal);
    r[static_cast<int>(PostEffect::Radiation)]   = PostResponseOf(kDriverRadiation);
    r[static_cast<int>(PostEffect::Thermal)]     = PostResponseOf(kDriverThermal);
    r[static_cast<int>(PostEffect::Link)]        = PostResponseOf(kDriverThermal);
    r[static_cast<int>(PostEffect::DoseDamage)]  = PostResponseOf(kDriverDose);
    return r;
}

// --------------------------------------------------------------------------
// One-time events
// --------------------------------------------------------------------------
enum class PostEventKind : uint8_t
{
    LensFracture = 0,   // the lens cracks (LensCrack.h); more cracks open as `severity` rises
    Count
};
inline constexpr int kPostEventCount = static_cast<int>(PostEventKind::Count);
enum class PostTrigger : uint8_t { Driver = 0, Time = 1 };

struct PostEvent
{
    bool        enable    = true;
    PostTrigger trigger   = PostTrigger::Driver;
    float       time      = 0.0f;              // Time: fires on the first frame at or after it, s
    uint8_t     driver    = kDriverTidalPeak;  // Driver: fires the first frame driver > threshold
    float       threshold = 0.90f;             // (the first lens-crack threshold, kCrackThreshold[0])
    // Lens fracture: cracks open when fired, and more open later as `severity` passes the
    // crack thresholds (LensCrack.h kCrackThreshold); at least `initial` cracks once fired.
    uint8_t     severity  = kDriverTidalPeak;
    int         initial   = 1;
    bool operator==(const PostEvent&) const = default;
};

constexpr std::array<PostEvent, kPostEventCount> DefaultPostEvents()
{
    return std::array<PostEvent, kPostEventCount>{};
}

} // namespace bhr::post
