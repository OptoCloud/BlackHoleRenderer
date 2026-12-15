#pragma once

// PostProcessCore/PostProcessCore.h - the post-process settings, the per-frame host
// builders and the C++ entry to the per-pixel effect math.
//
// The per-pixel math itself lives ONCE in Shaders/Post/PostShared.hlsli, written in the
// common subset of C++ and HLSL (Shaders/Post/PostCompat.hlsli). This header includes it
// inside namespace bhr::post, so the CPU backend (CpuPostProcessBackend: PostProcessor CLI,
// FlareLab, tests) and the GPU post chain (PostProcessGpu/GpuPostChain: live preview, VR,
// the app's exported frames, PostProcessor --gpu) run the same source. The shared functions
// take PostParams (flat scalars, MakePostParams below) instead of PostProcessSettings so the
// same bytes can be uploaded to the GPU.
//
// What stays here, C++ only: PostProcessSettings (with defaults and enum classes), the
// per-frame builders that run once per frame on the host (SensorUpsetAt, BuildLinkFrame,
// BuildCamOptics, BuildCamFrame) and the Half4 buffer helpers. Their results are plain
// structs the GPU receives as uploads.
//
// PRECISION NOTE: the post-process math is float throughout; the working buffers are RGBA16F
// (Half4 here, rgba16f images on the GPU), so both paths round at the same places.

#include "PostProcessCore/PostEffectTypes.h"
#include "Utils/Half.h"   // geo::Half4, geo::FloatToHalfBits, geo::ToHalf4
#include "Utils/GpuQualifiers.h"
#include "Utils/Math.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace bhr::post {

using geo::Half4;

// The shared per-pixel effects (and the structs they exchange with the host).
#include "Post/PostShared.hlsli"

// --------------------------------------------------------------------------
// Settings: one struct for the live preview, VR, the app's exported frames and the
// PostProcessor CLI. Defaults give a display-ready grade: ACES on, a touch of lens bloom,
// grain and flare off.
// --------------------------------------------------------------------------
enum class TonemapOperator : uint32_t
{
    None     = kTonemapNone,       // exposure + gamma only (no curve)
    Reinhard = kTonemapReinhard,
    ACES     = kTonemapACES,       // Narkowicz fit
    AgX      = kTonemapAgX,        // minimal AgX approximation
};


// --------------------------------------------------------------------------
// Lens flare: physically-based, two mechanisms (replaces the old
// John-Chapman screen-space smear). Grounded in:
//   * Kakimoto et al. 2004 "Glare Generation Based on Wave Optics": the
//     starburst is Fraunhofer diffraction of the aperture, |FFT(aperture)|^2,
//     sampled per-wavelength for chromatic streaks and splatted onto bright
//     light sources.
//   * Hullin et al. 2011 / Lee & Eisemann 2013 "Practical Real-Time Lens-Flare
//     Rendering": ghosts are inter-reflections between lens-element pairs,
//     placed by a paraxial ray-transfer (ABCD) matrix and tinted by the
//     antireflective-coating Fresnel response. Each pair of interfaces = one
//     ghost shaped like the aperture iris.
//
// EMITTERS: POINT SOURCES ONLY. Both mechanisms are driven by a list
// of "emitters" (FlareEmitter) that comes from the EXPLICIT point-light list
// (flareLightUV/Color: app auto-detect of discrete sources, manual add, CLI
// --flare-light). Ghosts and the starburst are the lens' response to an
// UNRESOLVED source; for an extended source (e.g. the thin bright fold line of
// an accretion disk near the horizon) the true ghost is the source image
// convolved with the ghost iris, and the true starburst is the image convolved
// with the PSF, i.e. a faint smear, never a crisp blob. The old default
// auto-extracted emitters from the brightest HDR blobs, which spawned point
// ghosts and starbursts all along such lines (physically wrong), so it is gone
// as a default. Auto extraction survives only as an opt-in (autoSourcesEnable /
// CLI --flare-auto-sources) and only accepts genuinely unresolved sources: a
// strict local maximum above sourceThreshold whose above-background energy is
// concentrated within ~2 px of the peak (anything elongated or extended is
// rejected). See ExtractFlareEmitters in LensFlareModel.cpp.
//
// The wavelength-dependent PSF and the ghost table are derived ONLY from the
// aperture/lens settings, so they are precomputed once on the host
// (LensFlareModel) and uploaded; the per-frame work is a gather over emitters,
// on the CPU backend.
// --------------------------------------------------------------------------
//
// ENERGY MODEL. The flare is a redistribution of source light, so everything is
// expressed as FLUX = radiance * area, with area in frame-height^2 units (a
// full-height square has area 1). An emitter carries the integrated flux of one
// bright blob; a ghost spreads (flux * reflectance) over its own area; a PSF texel
// holds the fraction of flux scattered into it. Consequences the old radiance-copy
// model got wrong: a big ghost is FAINT and a small one bright; a blob of N bright
// pixels drives ONE flare (not N stacked copies); nothing the lens adds can be
// brighter than the light that feeds it.
//
// The PSF is stored energy-normalized (sum of texels = 1 before the core is
// removed) times kFlarePsfStoreScale, which lifts the ~1e-9 streak tails into
// RGBA16F's normal range. Explicit point lights have no area of their own, so
// they get the nominal footprint kFlarePointLightArea (~4 px radius at 1080p).
// The k*Gain constants are the artistic calibration that maps this physical model
// onto scenes whose sources are only ~10-1000x white (a real sun is ~1e9x, which
// is what makes real flares visible at true lens reflectances).

// Lens-crack history sentinels (PostProcessSettings::fractureAxis).
inline constexpr float kFractureAxisUnknown = -1000.0f;  // use the current tidal axis
inline constexpr float kFractureAxisRadial  =  1000.0f;  // tension along the view: seeded heading

struct PostProcessSettings
{
    // Exposure + tone map (tone map defaults ON for the live view to look right).
    float           exposureEV = 0.0f;
    TonemapOperator tonemap    = TonemapOperator::ACES;
    float           gamma      = 2.2f;   // <= 0 disables the gamma encode

    // Bloom. Composited additively over the HDR. Two models:
    //   Lens  - the whole exposed image convolved (FFT) with the lens point spread
    //           function: a scatter halo (veiling glare, bloomIntensity = the
    //           fraction of light it moves) plus, with diffractionEnable, the
    //           aperture's diffraction pattern. No threshold: every pixel blooms in
    //           proportion to its energy, so a bright disk glows AND throws the same
    //           starburst a star does. The flare then draws ghosts only.
    //   Pyramid - the classic bright-pass mip pyramid (threshold/knee/scatter).
    enum class BloomMode : uint32_t { Pyramid = 0, Lens = 1 };
    bool      bloomEnable    = true;
    BloomMode bloomMode      = BloomMode::Lens;
    float     bloomThreshold = 1.0f;    // Pyramid only
    float     bloomKnee      = 0.5f;    // Pyramid only
    float     bloomIntensity = 0.05f;
    float     bloomScatter   = 0.85f;   // Pyramid only
    float     bloomHaloRadius = 0.004f; // Lens: scatter core radius, frame heights

    // Lens flare: physically-based (diffraction starburst + lens ghosts). See
    // the block above. Requires the bloom bright pyramid for emitter extraction;
    // the backend forces it built when flareEnable is set.
    bool  flareEnable    = false;
    float flareIntensity = 0.15f;   // master mix over the whole flare layer

    // Aperture (iris) shape: drives BOTH the diffraction PSF and the ghost
    // iris. apertureRoundness lerps polygon(0)->circle(1); apertureCurvature
    // bulges the blade edges outward (rounded diaphragm).
    int   apertureBlades    = 7;
    float apertureRotation  = 0.0f;   // radians
    float apertureRoundness = 0.10f;  // 0 = hard N-gon, 1 = perfect circle
    float apertureCurvature = 0.20f;  // 0 = straight blades, 1 = max bulge

    // Diffraction starburst (Kakimoto). diffractionScale is the PSF angular
    // size as a fraction of frame height; strength scales the streaks.
    bool  diffractionEnable   = true;
    float diffractionScale    = 0.55f;
    float diffractionStrength = 1.0f;
    // Aberration / defocus / sensor blur of the diffraction pattern, growing with
    // distance from its centre: sigma = 0.6 + softness * r (PSF texels). 0 = the
    // ideal lens (ruled, needle-sharp rays to the edge).
    float diffractionSoftness = 0.035f;

    // Dirt on the front element, in the pupil, so it acts through the PSF (bloom
    // and spikes) on every source alike. Opt-in.
    //   dust:   opaque grains -> a wide faint haze around bright things
    //   smudge: fingerprint ridges (phase) -> soft curved streaks of glare
    bool     lensDustEnable   = false;
    float    lensDust         = 0.5f;    // grain count, 1 = ~2000 grains (~5% of the light scattered)
    bool     lensSmudgeEnable = false;
    float    lensSmudge       = 0.6f;    // ridge strength
    uint32_t lensDirtSeed     = 7u;

    // Ghosts (Lee/Hullin). ghostStrength scales all ghosts; ghostDispersion
    // spreads the per-ghost coating tint across the spectrum.
    bool  ghostsEnable    = true;
    float ghostStrength   = 0.6f;
    float ghostDispersion = 0.30f;
    // Image: every ghost applied to the whole exposed image - flipped/scaled through
    // the frame centre, blurred by the iris, tinted - so a bright disk throws a soft
    // mirrored smear (the extended-source ghost), and a star its crisp iris blob.
    // Points: ghosts from the emitter list only.
    enum class GhostSource : uint32_t { Points = 0, Image = 1 };
    GhostSource ghostSource = GhostSource::Image;

    // Anamorphic streak: the horizontal blue line a cylindrical front element
    // throws across bright sources. 0 = off (spherical lens). streakLength is the
    // streak's half-width in frame heights.
    float anamorphicStreak = 0.0f;
    float streakLength     = 0.6f;

    // Optional auto extraction of UNRESOLVED point sources from the HDR (off by
    // default, see EMITTERS above). When enabled, strict local maxima whose
    // post-exposure luminance exceeds sourceThreshold AND whose energy is
    // concentrated within ~2 px are kept (brightest maxAutoSources), merged with
    // the explicit lights. Extended / elongated features never become emitters.
    bool  autoSourcesEnable = false;
    float sourceThreshold   = 2.0f;
    int   maxAutoSources    = 8;

    // Explicit point lights (app auto-detect + manual add; CLI --flare-light).
    // Screen-space uv + linear color. These are the ONLY flare emitters unless
    // autoSourcesEnable is set. Kept as a fixed array so PostProcessSettings stays a by-value POD.
    int  flareLightCount = 0;
    Vec2 flareLightUV[kMaxFlareLights]    = {};
    Vec3 flareLightColor[kMaxFlareLights] = {};

    // Film grain: applied in display space, AFTER the tone map.
    bool     grainEnable   = false;
    float    grainStrength = 0.06f;
    float    grainClump    = 1.8f;   // > 1 = coarser clusters
    float    grainChroma   = 0.12f;  // chroma noise as a fraction of luma
    uint32_t grainSeed     = 42u;
    uint32_t frameIndex    = 0u;     // animates grain + stress over time (live view)

    // Camera realism: the optics and the sensor of a real camera. All opt-in; at the
    // defaults the grade is bit-identical to an ideal camera.
    //   lateralCA  - lateral colour: R imaged larger than B; the R-B split at the frame
    //                corner in pixels (per 1080 rows). Real lenses: ~0.5-3 px.
    //   vignette   - natural (cos^4 law) light falloff toward the corners, as a mix
    //                (1 = the full law) for a lens of vertical field vignetteFovYDeg.
    //   sensorNoise - the digital camera's own noise: photon shot noise (Poisson in the
    //                signal, per colour channel) plus read noise. sensorGain is the ISO
    //                over base: white collects kSensorFullWell / gain electrons.
    float    lateralCA         = 0.0f;
    float    vignette          = 0.0f;
    float    vignetteFovYDeg   = 60.0f;
    bool     sensorNoiseEnable = false;
    float    sensorGain        = 8.0f;
    float    sensorReadNoise   = 3.0f;   // electrons rms

    // Camera stress & failure (sensor damage for a camera skimming a black hole).
    // POST-PROCESSING ONLY: driven by the PostProcessor CLI, never by the
    // renderer, never written into a raw render. Each strength is in [0,1+]
    // (0 = off and bit-identical to no stress step; ~0.3-0.5 tasteful; 1 severe)
    // and is meant to be driven per frame from physics by a timeline script.
    // Randomness is deterministic from stressSeed + frameIndex. See the
    // "Camera stress" block below.
    float    stressRadiation = 0.0f;   // particle hits: hot pixels, tracks, small blooms
    float    stressTidalCA   = 0.0f;   // per-channel radial (or axial) stretch
    float    stressThermal   = 0.0f;   // hot sensor: dark floor, hot/dead pixels, RTN, row noise
    float    stressLink      = -1.0f;  // transport + codec failures; < 0 = follow stressThermal
    // Physical: failures modelled on real sensors, links and codecs (dark current, RTN,
    // row noise, register upsets, lost/sheared lines, Bayer slips, slice loss, JPEG
    // desync). Classic: the original look (banding, dropouts, rectangles of garbage).
    // Camera: the classic look given physical causes inside the camera only (no link,
    // no codec): tidal stress deforms and cracks the optics, heat drives the readout
    // banding, dark current, noise and the shrinking full well (blooming, clipping),
    // radiation drives the readout upsets and the accumulated damage (hot pixels,
    // defect columns). See the "Camera style" block below.
    enum class GlitchStyle : uint32_t { Classic = 0, Physical = 1, Camera = 2 };
    GlitchStyle glitchStyle  = GlitchStyle::Physical;
    bool     tidalAxisEnable = false;  // false = radial about frame centre
    float    tidalAxisAngle  = 0.0f;   // stretch axis, radians, screen space (0 = +x, CCW)
    uint32_t stressSeed      = 0u;
    // Camera style, accumulated history (a timeline script integrates it; the CLI
    // grades one frame at a time). < 0 = estimate from this frame's strengths.
    float    stressDose      = -1.0f;  // integrated radiation, strength x seconds
    float    stressTidalPeak = -1.0f;  // highest tidal strength so far (lens cracks)
    float    crackShear      = 2.5f;   // camera style: how far the cracked fragments shift (x)
    // Camera style: which glass cracks. LensElement = an element near the aperture stop
    // (no visible line: every piece forms its own displaced image over the whole frame,
    // plus flare from the crack faces); CoverGlass = the flat glass over the sensor, near
    // focus (soft visible crack lines where the image steps). See LensCrack.h.
    enum class CrackSite : uint32_t { LensElement = 0, CoverGlass = 1 };
    CrackSite crackSite      = CrackSite::LensElement;
    // Camera style, lens-crack history (not stored): the screen tidal axis (radians, the
    // tidalAxisAngle convention) at the moment crack k formed, so a crack keeps its fault
    // line however the axis turns later. kFractureAxisUnknown = the current axis (single
    // stills), kFractureAxisRadial = the tension was along the view (seeded heading).
    float    fractureAxis[4] = {kFractureAxisUnknown, kFractureAxisUnknown,
                                kFractureAxisUnknown, kFractureAxisUnknown};
    // Camera style, rolling shutter: rotation from this frame's camera axes
    // (right, up, forward) to the previous frame's, row-major, and tan(fovY/2).
    bool     rsEnable        = false;
    float    rsRot[9]        = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    float    rsTanHalfFov    = 0.0f;
    float    rsReadout       = 0.5f;   // readout time / frame time when cool (grows with heat)

    // ---- Effect system (PostEffectTypes.h / PostEffects.h) -------------------------------
    // Every effect is enable + max + a response to the per-frame drivers; the grade of a frame
    // uses the settings ResolvePostFrame returns (strength = max * response). For the effects
    // above, the existing enable / strength fields ARE the effect's enable and max (so old
    // files and flags keep their meaning); the ones below fill the gaps. The camera-failure
    // strengths (stressRadiation, stressTidalCA, stressThermal, stressLink, stressDose) and
    // crackCount are per-frame RESULTS of the resolve, not authored (not stored).
    bool     anamorphicEnable  = true;   // max = anamorphicStreak
    bool     lateralCAEnable   = true;   // max = lateralCA
    bool     vignetteEnable    = true;   // max = vignette
    bool     tidalOpticsEnable = true;  float tidalOpticsMax = 1.0f;   // -> stressTidalCA
    bool     radiationEnable   = true;  float radiationMax   = 1.0f;   // -> stressRadiation
    bool     thermalEnable     = true;  float thermalMax     = 1.0f;   // -> stressThermal
    bool     linkEnable        = true;  float linkMax        = 1.0f;   // -> stressLink
    bool     doseEnable        = true;  float doseMax        = 1.0f;   // -> stressDose
    bool     crackEnable       = true;   // max = crackShear; when: events[LensFracture]
    std::array<PostResponse, kPostEffectCount> fxResponse = DefaultPostResponses();
    std::array<PostEvent, kPostEventCount>     events     = DefaultPostEvents();
    PostDriverMapping driverMapping;     // telemetry -> normalized drivers
    // Resolved per frame (not stored): open lens cracks, from the fracture event. < 0 = count
    // them from the tidal peak (CamTidalPeak), the older rule.
    int      crackCount = -1;

    // ---- VHS (Post/PostVhs.hlsli, PostProcessCore/Vhs.h) ---------------------------------
    // The recording medium, last in the chain: the graded display image goes onto a VHS tape
    // and is played back, simulated as signals (FM luma, colour-under chroma, heads, tape,
    // servo, playback electronics, display sync). Effect max = vhsWear (tape and head wear,
    // the one knob the drivers move); the rest describe the format, decks and display.
    enum class VhsFormat  : uint32_t { NTSC = 0, PAL = 1 };
    enum class VhsSpeed   : uint32_t { SP = 0, LP = 1, EP = 2 };
    enum class VhsDisplay : uint32_t { TV = 0, LineTBC = 1 };
    bool       vhsEnable      = false;
    float      vhsWear        = 0.3f;    // 0 off (the effect strength), 0.05 nearly fresh .. 1 worn .. 2 wrecked
    VhsFormat  vhsFormat      = VhsFormat::NTSC;
    VhsSpeed   vhsSpeed       = VhsSpeed::SP;
    int        vhsGenerations = 1;       // 1 = the original tape, 2 = a dub of it, ...
    float      vhsTracking    = 0.0f;    // tracking control: head off the track centre, x pitch
    float      vhsTension     = 1.0f;    // record/play tension mismatch (skew), x the default
    float      vhsJitter      = 1.0f;    // drum time base error, x the default
    float      vhsHeadSwitch  = 6.5f;    // head switch point, lines before V sync
    float      vhsSharpness   = 0.5f;    // playback detail enhancer
    float      vhsHeadClog    = 0.0f;    // second head clogged with oxide, 0 .. 1
    float      vhsNoise       = 1.0f;    // tape and head noise, x the default
    VhsDisplay vhsDisplay     = VhsDisplay::TV;
    uint32_t   vhsSeed        = 1u;      // decks and tape

    bool operator==(const PostProcessSettings&) const = default;
};

// True when the grade changes from frame to frame with nothing else changing: effects seeded by
// the frame index (film grain, sensor noise, particle hits, thermal and link failures, tape wear).
// A settled picture has to be graded again every frame while any of them is on, or it freezes.
inline bool PostIsTemporal(const PostProcessSettings& s)
{
    return s.grainEnable || s.sensorNoiseEnable || s.stressRadiation > 0.0f || s.stressThermal > 0.0f ||
           s.stressLink > 0.0f || (s.vhsEnable && s.vhsWear > 0.0f);
}


// Bloom pyramid geometry, shared by the backend's allocation and dispatch.
inline constexpr int kBloomLevels = 5;

inline uint32_t BloomMipDim(uint32_t full, int level)
{
    uint32_t d = full;
    for (int i = 0; i <= level; ++i)
        d = (d + 1u) / 2u;
    return d > 1u ? d : 1u;
}

// Half <-> float: Utils/Half.h (geo::FloatToHalfBits, geo::HalfBitsToFloat).
using geo::HalfBitsToFloat;

inline Vec4 LoadHalf4(const Half4* buf, int x, int y, int w) { return ImgLoad(buf, x, y, w); }

inline Vec4 LoadHalf4Clamped(const Half4* buf, int x, int y, int w, int h)
{
    return ImgLoadClamped(buf, x, y, w, h);
}

inline void StoreHalf4(Half4* buf, int x, int y, int w, const Vec3& rgb, float a)
{
    buf[static_cast<size_t>(y) * w + x] = geo::ToHalf4(rgb, a);
}

// The flat per-frame parameters the shared math reads.
inline PostParams MakePostParams(const PostProcessSettings& s)
{
    PostParams p{};
    p.exposureEV          = s.exposureEV;
    p.tonemap             = static_cast<uint>(s.tonemap);
    p.gamma               = s.gamma;
    p.bloomEnable         = s.bloomEnable ? 1u : 0u;
    p.bloomMode           = static_cast<uint>(s.bloomMode);
    p.bloomThreshold      = s.bloomThreshold;
    p.bloomKnee           = s.bloomKnee;
    p.bloomIntensity      = s.bloomIntensity;
    p.bloomScatter        = s.bloomScatter;
    p.flareEnable         = s.flareEnable ? 1u : 0u;
    p.flareIntensity      = s.flareIntensity;
    p.apertureBlades      = s.apertureBlades;
    p.apertureRotation    = s.apertureRotation;
    p.apertureRoundness   = s.apertureRoundness;
    p.apertureCurvature   = s.apertureCurvature;
    p.diffractionEnable   = s.diffractionEnable ? 1u : 0u;
    p.diffractionScale    = s.diffractionScale;
    p.diffractionStrength = s.diffractionStrength;
    p.ghostsEnable        = s.ghostsEnable ? 1u : 0u;
    p.ghostStrength       = s.ghostStrength;
    p.ghostSource         = static_cast<uint>(s.ghostSource);
    p.anamorphicStreak    = s.anamorphicStreak;
    p.streakLength        = s.streakLength;
    p.grainEnable         = s.grainEnable ? 1u : 0u;
    p.grainStrength       = s.grainStrength;
    p.grainClump          = s.grainClump;
    p.grainChroma         = s.grainChroma;
    p.grainSeed           = s.grainSeed;
    p.frameIndex          = s.frameIndex;
    p.lateralCA           = s.lateralCA;
    p.vignette            = s.vignette;
    p.vignetteFovYDeg     = s.vignetteFovYDeg;
    p.sensorNoiseEnable   = s.sensorNoiseEnable ? 1u : 0u;
    p.sensorGain          = s.sensorGain;
    p.sensorReadNoise     = s.sensorReadNoise;
    p.stressRadiation     = s.stressRadiation;
    p.stressTidalCA       = s.stressTidalCA;
    p.stressThermal       = s.stressThermal;
    p.stressLink          = s.stressLink;
    p.glitchStyle         = static_cast<uint>(s.glitchStyle);
    p.tidalAxisEnable     = s.tidalAxisEnable ? 1u : 0u;
    p.tidalAxisAngle      = s.tidalAxisAngle;
    p.stressSeed          = s.stressSeed;
    p.stressDose          = s.stressDose;
    p.stressTidalPeak     = s.stressTidalPeak;
    return p;
}

// Settings overloads of the shared predicates (host-side decisions, once per frame).
inline bool     LensBloomActive(const PostProcessSettings& s)    { return LensBloomActive(MakePostParams(s)); }
inline float    BloomMix(const PostProcessSettings& s)           { return BloomMix(MakePostParams(s)); }
inline bool     PhysicalGlitch(const PostProcessSettings& s)     { return PhysicalGlitch(MakePostParams(s)); }
inline bool     CameraGlitch(const PostProcessSettings& s)       { return CameraGlitch(MakePostParams(s)); }
inline bool     CameraStressActive(const PostProcessSettings& s) { return CameraStressActive(MakePostParams(s)); }
inline uint32_t StressFrameSeed(const PostProcessSettings& s)    { return StressFrameSeed(MakePostParams(s)); }
inline float    LinkStrength(const PostProcessSettings& s)       { return LinkStrength(MakePostParams(s)); }
inline float    CamDose(const PostProcessSettings& s)            { return CamDose(MakePostParams(s)); }
inline float    CamTidalPeak(const PostProcessSettings& s)       { return CamTidalPeak(MakePostParams(s)); }
inline Vec3     ApplyTonemap(const Vec3& hdr, TonemapOperator op) { return ApplyTonemap(hdr, static_cast<uint>(op)); }


// --------------------------------------------------------------------------
// Camera stress & failure. POST-PROCESSING ONLY: these effects are
// applied by the post-process backends for the PostProcessor CLI; they never
// touch the renderer or a raw render. A camera skimming a black hole takes
// three kinds of damage, each a separate per-pixel BHR_HD function run by the
// CPU backend. Every effect is gated on its strength > 0,
// so strength 0 runs exactly the pre-existing code path (bit-identical).
//
// Where each sits in the chain:
//   * Tidal chromatic aberration -> HDR, inside the composite, BEFORE the tone
//     map: each channel samples (bilinear) the HDR + bloom + flare at its own
//     stretched position (R magnified, B shrunk; or stretched along / squeezed
//     across tidalAxisAngle). It is an image-forming distortion, so it acts on
//     the optical image.
//   * Radiation hits -> HDR energy added in the composite BEFORE the tone map
//     (post-exposure units, so a hit's brightness does not depend on the
//     grade's exposure), NOT aberrated (they land on the sensor, after the
//     optics). The backend also adds them into a private copy of the input
//     that feeds the bloom pyramid (StageSensorHits), so hits bloom and grade
//     like real light. They never feed flare emitters (a sensor hit never went
//     through the lens), and the caller's input buffer is never modified.
//   * Thermal / power failure -> display image, at the very END (after grain),
//     since dead pixels, line dropouts and block dropouts are readout failures.
//
// Hits are generated on a cell grid: each cell owns a few candidate hits that
// exist with a probability set by the strength; a pixel gathers the 3x3
// neighbouring cells (the longest track is shorter than a cell). That keeps
// the work per pixel bounded and lets the same pure function run as a gather
// on the GPU and the CPU.
// --------------------------------------------------------------------------

// --- d) Physical style, sensor side (HDR, in the composite) -------------------
// What a hot, irradiated CMOS sensor does to the signal, after the optics and
// before the tone map :
//   * dark current doubles every ~7 C: a raised black floor, grainy because each
//     pixel has its own dark rate (DSNU), plus a FIXED map of hot pixels 10-1000x
//     the median that brighten - and so appear - as the sensor heats;
//   * dead pixels (fixed map, more with damage) read zero;
//   * random telegraph noise: a fixed set of pixels blinking between 2-3 levels;
//   * row noise: a fresh offset per row each frame (the column ADCs share one
//     reference) and a supply-ripple band beating with the line rate, drifting
//     from frame to frame. Additive, so they show in the shadows;
//   * radiation register upsets (SEU/SEFI, driven by stressRadiation): a gain or
//     black-level register flips, or an ADC bit sticks (contour bands), and the
//     image HOLDS that step for many frames until the camera resets (one black
//     frame) - step-and-hold, never per-frame jitter;
//   * shot + read noise (sensorNoiseEnable): Poisson in the signal.

// The register state of the camera this frame (one per frame, not per pixel).
inline SensorUpset SensorUpsetAt(const PostProcessSettings& s)
{
    SensorUpset u;
    const float r = s.stressRadiation;
    if (!(r > 0.0f) || !PhysicalGlitch(s)) return u;
    const float rate = kUpsetsPerFrameAtFull * r * r;
    for (int back = 0; back <= kUpsetMaxHold && static_cast<uint32_t>(back) <= s.frameIndex; ++back)
    {
        const uint32_t j = s.frameIndex - static_cast<uint32_t>(back);
        uint32_t hh = StressHash(s.stressSeed, j, 0x5E0u, 0x1u);
        if (StressU01(hh) >= rate) continue;
        // The newest upset decides: it holds `hold` frames, then the reset frame
        // clears it and everything before it.
        hh = StressHash(hh);
        const int hold = 6 + static_cast<int>(StressU01(hh) * static_cast<float>(kUpsetMaxHold - 6));
        if (back > hold) return u;
        if (back == hold) { u.reset = true; return u; }
        hh = StressHash(hh); const float kind = StressU01(hh);
        hh = StressHash(hh); const float a    = StressU01(hh);
        if (kind < 0.45f)
            u.gain = a < 0.5f ? 0.45f + 0.9f * a : 1.0f + 1.6f * (a - 0.5f);   // 0.45..0.9 or 1..1.8
        else if (kind < 0.70f)
            u.offset = 0.002f + 0.010f * a;
        else
        {
            const uint32_t bit = 1u << (6 + static_cast<int>(a * 5.0f));     // bit 6..10 of 12
            hh = StressHash(hh);
            if (StressU01(hh) < 0.7f) u.adcClear = bit; else u.adcSet = bit;
        }
        return u;
    }
    return u;
}

// --- e) Physical style, link side (display image, at the very end) ------------
// The image as it crossed a failing link and codec. The receiver and decoder
// behaviours are the documented ones:
//   * transport (MIPI CSI-2 / SpaceWire): a lost line either shifts everything
//     below up (contiguous DMA; the bottom keeps the previous frame), repeats the
//     last good line, or stays zero; a wrong line length shears the rest of the
//     frame diagonally with wrap-around (an odd pixel count also swaps the Bayer
//     phase -> green/magenta); lost frame sync rolls the image vertically with the
//     blanking interval as a black seam;
//   * raw domain: a Bayer phase slip swaps R/G and G/B for the rest of a run of
//     rows; a corrupted raw word demosaics into a small cross tinted the colour of
//     its filter site (never a random colour);
//   * codec (H.264 in 16x16 macroblocks, raster order): a lost slice is a run of
//     macroblocks starting mid-row, filled with grey (Y=U=V=128), dark green (a
//     zeroed buffer) or the previous frame (concealment), or the rest of the frame
//     when the decoder gives up; in the following P-frames it smears along
//     corrupted motion vectors until the next keyframe;
//   * JPEG desync: from one block to the end of its MCU row, wrong AC coefficients
//     (DCT basis stripes and checkers) and a drifting DC (brightness and colour).
// No previous frame is kept: "previous frame" content is the current one displaced
// by the camera's global motion, which is what it looks like for a moving camera.
// The frame's link events, drawn once per frame.
inline LinkFrame BuildLinkFrame(const PostProcessSettings& s, int w, int h)
{
    LinkFrame f;
    const float L = std::fmin(LinkStrength(s), 2.0f);
    if (!PhysicalGlitch(s) || !(L > 0.0f) || w <= 0 || h <= 0) return f;
    f.active = true;
    const uint32_t fs    = StressFrameSeed(s) ^ 0xC0FFEEu;
    const float    L2    = L * L;
    const float    L15   = L * std::sqrt(L);
    const float    scale = static_cast<float>(h) / 720.0f;

    // Lost lines, sorted by row.
    for (int k = 0; k < kLinkMaxDrops; ++k)
    {
        if (LinkU(fs, 1u, k) >= 0.45f * L2) continue;
        const int   y  = static_cast<int>(LinkU(fs, 2u, k) * static_cast<float>(h));
        const float rn = LinkU(fs, 3u, k);
        const float rm = LinkU(fs, 4u, k);
        int i = f.nDrops++;
        f.dropY[i]    = y;
        f.dropN[i]    = 1 + static_cast<int>(rn * rn * 10.0f * scale);
        f.dropMode[i] = rm < 0.3f ? 0 : (rm < 0.6f ? 1 : 2);
        for (; i > 0 && f.dropY[i - 1] > f.dropY[i]; --i)
        {
            const int ty = f.dropY[i], tn = f.dropN[i], tm = f.dropMode[i];
            f.dropY[i] = f.dropY[i - 1]; f.dropN[i] = f.dropN[i - 1]; f.dropMode[i] = f.dropMode[i - 1];
            f.dropY[i - 1] = ty; f.dropN[i - 1] = tn; f.dropMode[i - 1] = tm;
        }
    }
    if (LinkU(fs, 5u, 0u) < 0.04f * L2)
    {   // lost frame sync: vertical roll
        f.rollV   = 1 + static_cast<int>(LinkU(fs, 5u, 1u) * static_cast<float>(h - 1));
        f.rollBar = std::max(2, static_cast<int>(0.035f * static_cast<float>(h)));
    }
    if (LinkU(fs, 6u, 0u) < 0.10f * L2)
    {   // wrong line length from here on: diagonal shear
        f.shearY = static_cast<int>((0.05f + 0.9f * LinkU(fs, 6u, 1u)) * static_cast<float>(h));
        f.shearX = static_cast<int>(LinkU(fs, 6u, 2u) * static_cast<float>(w));
        f.shearK = (1 + static_cast<int>(LinkU(fs, 6u, 3u) * 3.0f)) * (LinkU(fs, 6u, 4u) < 0.6f ? 1 : -1);
    }
    if (LinkU(fs, 7u, 0u) < 0.12f * L2)
    {   // Bayer phase slip
        f.slipY = static_cast<int>(LinkU(fs, 7u, 1u) * static_cast<float>(h));
        f.slipX = static_cast<int>(LinkU(fs, 7u, 2u) * static_cast<float>(w));
        const float rr = LinkU(fs, 7u, 4u);
        f.slipRows = LinkU(fs, 7u, 3u) < 0.3f ? h : 1 + static_cast<int>(rr * rr * 30.0f * scale);
    }
    f.flipRate = 4.0e-5f * L2;
    f.flipSeed = fs ^ 0xF11Bu;
    f.gmx = static_cast<int>((LinkU(fs, 8u, 0u) - 0.5f) * 12.0f * scale);
    f.gmy = static_cast<int>((LinkU(fs, 8u, 1u) - 0.5f) * 12.0f * scale);

    // Lost slices: drawn per frame j and kept (smearing) until the next keyframe.
    const int mbW = (w + 15) / 16, mbH = (h + 15) / 16, total = mbW * mbH;
    const uint32_t gopStart = s.frameIndex - s.frameIndex % static_cast<uint32_t>(kCodecGop);
    for (int back = 0; back <= kCodecMaxAge && f.nSlices < kLinkMaxSlices; ++back)
    {
        if (static_cast<uint32_t>(back) > s.frameIndex - gopStart) break;
        const uint32_t j  = s.frameIndex - static_cast<uint32_t>(back);
        const uint32_t js = StressHash(s.stressSeed * 0x9E3779B1u + 0x5BD1E995u, j, 0xC0DEu, 0u);
        for (uint32_t e = 0; e < 2u && f.nSlices < kLinkMaxSlices; ++e)
        {
            if (LinkU(js, e, 0u) >= 0.22f * L15) continue;
            LinkSlice& sl = f.slice[f.nSlices++];
            sl.m0 = static_cast<int>(LinkU(js, e, 1u) * static_cast<float>(total));
            const float rn = LinkU(js, e, 2u);
            sl.n  = rn < 0.07f ? total - sl.m0
                               : std::max(1, static_cast<int>((0.3f + 3.5f * rn * rn) * static_cast<float>(mbW)));
            const float rm = LinkU(js, e, 3u);
            sl.mode = rm < 0.35f ? 0 : (rm < 0.55f ? 1 : (rm < 0.8f ? 2 : 3));
            sl.age  = back;
            sl.mvx  = static_cast<int>((LinkU(js, e, 4u) - 0.5f) * 24.0f * scale);
            sl.mvy  = static_cast<int>((LinkU(js, e, 5u) - 0.5f) * 10.0f * scale);
            sl.seed = StressHash(js, e, 0x51Cu, 0u);
        }
    }

    if (LinkU(fs, 9u, 0u) < 0.15f * L15)
    {   // JPEG desync to the end of one MCU row
        f.jpegRow   = static_cast<int>(LinkU(fs, 9u, 1u) * static_cast<float>(mbH));
        f.jpegBx0   = static_cast<int>(LinkU(fs, 9u, 2u) * static_cast<float>(w / 8));
        f.jpegShift = static_cast<int>((LinkU(fs, 9u, 3u) - 0.5f) * 8.0f);
        f.jdY       = (LinkU(fs, 9u, 4u) - 0.5f) * 0.03f;
        f.jdCb      = (LinkU(fs, 9u, 5u) - 0.5f) * 0.04f;
        f.jdCr      = (LinkU(fs, 9u, 6u) - 0.5f) * 0.04f;
        f.jpegSeed  = StressHash(fs, 0x1BE6u, 0u, 0u);
    }
    return f;
}

// --------------------------------------------------------------------------
// Camera style (GlitchStyle::Camera): the classic failure look, each element
// given a cause inside the camera (optics + sensor + readout; no link, no codec).
//
//   tidal (stressTidalCA; stressTidalPeak = the highest so far) -> the OPTICS deform:
//     defocus growing with stress, astigmatism stretching points along the tidal
//     axis (sagittal/tangential, i.e. radial, when there is no axis), and past a
//     peak of ~0.9 the front element cracks (LensCrack.h: the crack is out of focus,
//     so it shows as a soft band where the fragments' images double and step, plus
//     diffraction streaks and haze from the crack faces). Crack geometry is fixed per
//     camera (stressSeed); cracks never close (they follow the peak, not the current
//     stress). The tidal CA of the other styles stays on top.
//   thermal -> the SENSOR and its readout: ripple on the ramp-ADC reference is a gain
//     error per row, so bands drift down the frame and a hum bar rolls (the classic
//     banding, now multiplicative in the raw signal); supply-sag flicker; temporal row
//     noise; dark current doubling every ~7 C with per-pixel DSNU (glowing grainy
//     shadows); shot + read noise growing as the conversion gain drops; dark charge
//     eats the full well, so bright light saturates, spills along its column
//     (blooming, computed by the backend) and clips hard; the readout clock slows,
//     so the rolling-shutter skew grows (when the camera motion is known).
//   radiation (rate) -> single-event effects in the READOUT, with heat-induced timing
//     faults (readout-fault strength q = max(radiation, thermal)): row-driver/address
//     upsets (a row reads black, a stuck ADC code, saturated, or another row's data),
//     a column-ADC bank losing its ramp partway along a row, line-memory bursts
//     (raw words corrupted in 8x2 cells over a bank-aligned window) - all for one
//     frame - and register upsets that LATCH a bank-aligned window (dead bank, stuck
//     code, gain step, or a bit-flipped read address = displaced copy) until the next
//     watchdog tick resets the camera (that frame is a dark frame). Plus the particle
//     hits shared with the other styles.
//   dose (integrated radiation, stressDose) -> PERMANENT damage: hot pixels (brighter
//     as it heats), dead and stuck pixels, defect columns (dead, hot or low gain,
//     often from a damaged pixel down). Each defect has a fixed per-site hash compared
//     against a threshold that rises with dose: the same sites stay bad, more join.
//
// Everything is a pure function of (pixel, frame, seed, strengths, dose, peak, camera
// motion): deterministic, and coherent in time because persistent things ignore the
// frame index and moving things advance with it.
// --------------------------------------------------------------------------
inline CamOptics BuildCamOptics(const PostProcessSettings& s, int w, int h)
{
    CamOptics o;
    if (!CameraStressActive(s) || w <= 0 || h <= 0) return o;
    const float H = static_cast<float>(h);
    const float T = std::fmin(s.stressTidalCA, 2.0f);
    o.expo = std::exp2(s.exposureEV);

    // Defocus + astigmatism: the element flexes, focus walks off, and the two focal
    // lines split along the stress axis.
    const float r0 = kCamDefocus * H * T * std::sqrt(T);
    o.ra    = r0 + kCamAstig * H * T * T;
    o.rb    = r0;
    o.axial = s.tidalAxisEnable;
    o.axis  = Vec2(std::cos(s.tidalAxisAngle), -std::sin(s.tidalAxisAngle));
    if (o.ra >= 0.6f)
        o.taps = std::clamp(static_cast<int>(10.0f + 1.2f * o.ra * std::fmax(o.rb, 1.0f)), 10, 72);

    // Rolling shutter: a row is read `readout` frames after the one above; the readout
    // clock slows as the camera overheats.
    if (s.rsEnable && s.rsTanHalfFov > 0.0f)
    {
        o.rs = true;
        for (int i = 0; i < 9; ++i) o.rot[i] = s.rsRot[i];
        o.focal   = 0.5f * H / s.rsTanHalfFov;
        o.readout = s.rsReadout * (1.0f + 2.0f * std::fmin(s.stressThermal, 1.5f));
    }

    o.active = o.taps > 0 || o.rs;
    return o;
}

// A bank-aligned upset window from a hash stream (classic rectangle sizes).
inline CamBlock CamMakeBlock(uint32_t hb, int w, int h, int bank, bool latched)
{
    CamBlock b;
    auto u = [&]() { hb = StressHash(hb); return StressU01(hb); };
    const float W = static_cast<float>(w), H = static_cast<float>(h);
    const float rw = u(), rh = u(), rx = u(), ry = u(), rk = u();
    const int nb  = std::max(1, static_cast<int>((0.06f + 0.40f * rw * rw) * W / static_cast<float>(bank) + 0.5f));
    const int bh  = std::max(8, (static_cast<int>((0.015f + 0.16f * rh * rh) * H) / 8) * 8);
    const int bx  = static_cast<int>(rx * static_cast<float>(std::max(1, w / bank - nb / 2)));
    b.x0 = bx * bank;
    b.x1 = std::min(w, b.x0 + nb * bank);
    b.y0 = (static_cast<int>(ry * (H - 0.5f * static_cast<float>(bh))) / 8) * 8;
    b.y1 = std::min(h, b.y0 + bh);
    if (latched)
    {   // register upsets: a dead bank window, a stuck code, a flipped address bit, a gain step
        b.kind = rk < 0.30f ? 0 : (rk < 0.50f ? 1 : (rk < 0.85f ? 3 : 4));
    }
    else
    {   // one-frame line-memory / DMA faults: zeroed burst, stuck code, corrupted words
        b.kind = rk < 0.55f ? 0 : (rk < 0.75f ? 1 : 2);
    }
    const float r2 = u();
    b.level = b.kind == 4 ? (r2 < 0.5f ? 0.35f + 0.4f * r2 : 1.6f + 1.4f * r2) : 0.15f + 0.3f * r2;
    if (b.kind == 3)
    {   // the window reads from an address with one bit flipped: banks across or 8-row blocks down
        const int bit = 1 + static_cast<int>(u() * 3.0f);
        if (u() < 0.6f) b.dx = (u() < 0.5f ? -1 : 1) * bank * (1 << bit);
        else            b.dy = (u() < 0.5f ? -1 : 1) * 8 * (1 << (bit + 1));
    }
    b.seed    = StressHash(hb, 0xB10Cu, 0u, 0u);
    b.latched = latched;
    return b;
}

inline CamFrame BuildCamFrame(const PostProcessSettings& s, int w, int h)
{
    CamFrame f;
    if (!CameraStressActive(s) || w <= 0 || h <= 0) return f;
    f.active = true;
    const float H = static_cast<float>(h), scale = H / 720.0f;
    f.t    = std::fmin(s.stressThermal, 2.0f);
    f.q    = std::fmin(std::fmax(s.stressRadiation, s.stressThermal), 2.0f);
    f.dmg  = CamDamage(CamDose(s));
    f.expo = std::exp2(s.exposureEV);
    f.fs   = StressFrameSeed(s) ^ 0xCA3E7Au;
    f.bank = std::max(8, static_cast<int>(32.0f * scale + 0.5f));
    const float t = f.t, q = f.q;
    const uint32_t cam = StressHash(s.stressSeed, 0xCA3u, 0u, 0u);   // fixed per camera
    const float frame = static_cast<float>(s.frameIndex);

    // Wells, dark current, noise.
    f.sat  = kCamWellCool * std::exp2(-kCamWellStops * t);
    f.dark = kCamDarkAtFull * (std::exp2(6.0f * t) - 1.0f) / 63.0f * (1.0f + 0.10f * CamDose(s));
    f.ne   = 20000.0f / (1.0f + 8.0f * t);
    f.bloomLen = (3.0f + 40.0f * t) * scale;

    // Readout gain errors: supply sag (flicker, smooth in time but fast), ripple bands
    // drifting down the frame, and a hum bar rolling through it.
    f.flick = 1.0f + 0.22f * t * (StressValueNoise1D(frame * 0.7f, cam ^ 0xF11Cu) - 0.5f) * 2.0f;
    f.bandPer   = (10.0f + 8.0f * StressU01(StressHash(cam, 1u, 0u, 0u))) * scale;
    f.bandPhase = frame * (0.35f + 0.3f * StressU01(StressHash(cam, 2u, 0u, 0u)));
    f.barW = (0.06f + 0.08f * StressU01(StressHash(cam, 3u, 0u, 0u))) * H;
    const float barSpeed = 0.012f + 0.010f * StressU01(StressHash(cam, 4u, 0u, 0u));   // frame heights per frame
    const float barPh = StressU01(StressHash(cam, 5u, 0u, 0u)) + barSpeed * frame;
    f.barY = (barPh - std::floor(barPh)) * (H + 2.0f * f.barW) - f.barW;
    f.barS = StressU01(StressHash(cam, 6u, 0u, 0u)) < 0.5f ? -1.0f : 1.0f;

    // Permanent damage.
    f.hotFrac   = 1e-4f + 3.0e-3f * f.dmg;
    f.deadFrac  = 3.0e-4f * f.dmg;
    f.stuckFrac = 2.0e-4f * f.dmg;
    f.colFrac   = 0.006f * f.dmg * f.dmg;

    // One-frame readout faults.
    f.rowRate  = 0.012f * q * q;
    f.partRate = 0.004f * q * q;
    for (int b = 0; b < 3 && f.nBlocks < kCamMaxBlocks; ++b)
    {
        const uint32_t hb = StressHash(f.fs, static_cast<uint32_t>(b), 0xD0u, 0u);
        if (StressU01(hb) >= 0.40f * q * std::sqrt(q)) continue;
        f.blk[f.nBlocks++] = CamMakeBlock(hb, w, h, f.bank, false);
    }

    // Latched register upsets since the last watchdog tick; a tick with any upset
    // pending resets the camera (a dark frame) and clears them.
    const float r = std::fmin(s.stressRadiation, 2.0f);
    const float latchRate = 0.06f * r * r;
    if (latchRate > 0.0f)
    {
        const uint32_t phase = StressHash(s.stressSeed, 0x7D06u, 0u, 0u) % static_cast<uint32_t>(kCamWatchdog);
        const uint32_t fi    = s.frameIndex;
        const uint32_t since = (fi + phase) % static_cast<uint32_t>(kCamWatchdog);   // frames since the last tick
        auto latchedAt = [&](uint32_t j) { return StressHash(s.stressSeed, j, 0x1A7Cu, 0u); };
        if (since == 0u)
        {
            for (uint32_t back = 1; back <= static_cast<uint32_t>(kCamWatchdog) && back <= fi; ++back)
                if (StressU01(latchedAt(fi - back)) < latchRate) { f.reset = true; break; }
        }
        else
        {
            for (uint32_t back = 0; back < since && back <= fi && f.nBlocks < kCamMaxBlocks; ++back)
            {
                const uint32_t hl = latchedAt(fi - back);
                if (StressU01(hl) < latchRate)
                    f.blk[f.nBlocks++] = CamMakeBlock(hl, w, h, f.bank, true);
            }
        }
    }
    return f;
}

} // namespace bhr::post
