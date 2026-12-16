#pragma once

// PostProcessCore/PostSettings.h - the post-process settings: one struct for the live preview,
// VR, the app's exported frames and the PostProcessor CLI, with its enum classes and the
// constants and plain structs it shares with the shaders (Shaders/Post/PostCommon.hlsli).
// No per-pixel code: the per-frame host builders are PostFrameBuilders.h, the per-pixel
// effects PostKernels.h.

#include "PostProcessCore/PostEffectTypes.h"
#include "Utils/Half.h"   // geo::Half4 (PostCompat.hlsli's image type)
#include "Utils/Math.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace bhr::post {

using geo::Half4;

// Enumerations, flare constants, FlareEmitter / FlareGhost and PostParams.
#include "Post/PostCommon.hlsli"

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
    // Peak / paper white of the HDR display the picture is shown on, set by the host each frame
    // (never saved or loaded; the files stay display independent): above 1 the tone map rolls
    // off to it instead of to 1 (ApplyTonemap). 1 = an SDR display.
    float           displayHeadroom = 1.0f;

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

} // namespace bhr::post
