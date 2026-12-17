#pragma once

#include <algorithm>
#include <bit>
#include <cmath>

#include "Utils/Math.h"

#include <cstdint>

namespace bhr {

// --------------------------------------------------------------------------
// BlackHoleParams - CPU representation of a single black hole.
//
// Used in two ways:
//   1. As a plain host struct for ImGui editing and presets.
//   2. Converted to a GPU-friendly layout (GpuBlackHole) and uploaded to a UBO
//      for the geodesic integrator shaders.
// --------------------------------------------------------------------------
struct BlackHoleParams
{
    // Geometry
    DVec3  center        = DVec3(0.0, 0.0, 0.0);
    double mass          = 1.0;              // M in geometric units (G=c=1)
    double spin          = 0.9;              // a in [-M, M]. |a| <= M.
    double influenceMul  = 50.0;             // influence radius as multiple of M

    // Thin equatorial accretion disk (opaque, blackbody + relativistic g).
    bool   diskEnabled    = true;
    double diskInnerRadius = 4.0;
    int    diskDirection   = 1;        // orbit: +1 counterclockwise about +Z (spin axis), -1 clockwise.
                                       // With the spin: s a > 0 prograde, s a < 0 retrograde (Disk.hlsl)
    double diskOuterRadius = 20.0;
    // --- Disk look (Shaders/BlackHole/Disk.hlsl + DiskPattern.hlsl). Limits in the UI. ---
    float  diskPeakTempK   = 4700.0f;  // gas temperature at the emission peak, r = (49/36) r_in
    float  diskEmission    = 2.6f;     // radiance scale at the peak (an exposure, not physics)
    float  diskContrast    = 1.0f;     // 0 = smooth plate, 1 = full streak/filament structure
    float  diskOpacity     = 1.0f;     // 0 = transparent wisps only, 1 = default, 2 = nearly solid
    float  diskWinding     = 26.0f;    // Keplerian shear age: how tightly blobs are wound up
    float  diskGapDepth    = 0.55f;    // depth of the carved ring gaps, 0..1
    float  photonRingGain  = 1.0f;     // optional artistic gain; physical baseline is the default
    float  diskThickness   = 0.05f;    // scale height H/r of the volumetric plasma disk (default: a real volume)
                                       // (Shaders/BlackHole/DiskVolume.hlsl); 0 = thin sheet
    float  diskScattering  = 0.0f;     // volume only: electron scattering vs absorption, 0 = absorbing
    float  cameraHover     = 0.0f;     // camera observer: 0 = infalling slice-normal, 1 = hovering ZAMO
    float  cameraVelocityBlend = 0.0f; // 0..1: blend the camera observer (above) toward the supplied camera
                                       // 4-velocity cameraVel (TetradKS.hlsl CameraObserverKS); no effect without one
    float  skyDoppler      = 1.0f;     // 0..1: frequency shift of the sky seen by the camera (motion + gravity):
                                       // 1 = physical (SkyLookup.hlsl SkyDopplerKS), 0 = the sky as authored
    // RUNTIME ONLY (not a timeline/preset field, never saved): the camera's 4-velocity u^mu
    // (t, x, y, z), contravariant Kerr-Schild, hole-relative, from the current timeline sample's
    // telemetry (Timeline::Evaluate / Application). u^t <= 0 = none.
    DVec4  cameraVel       = DVec4(0.0);
    // RUNTIME ONLY: the camera's offset from the hole in parsecs, set by the app every frame
    // from the tiered position (App/UniverseNav.h). The starfield is seen from the hole's field
    // position plus this, so stars have parallax and can be flown to.
    DVec3  starfieldObserverPc = DVec3(0.0);
    // RUNTIME ONLY: the generated near stars the app streams (Universe/NearStars.h): the GPU
    // address of the buffer, the radius they cover (pc) and the bins per cube face side.
    // Address 0 = none: the starfield draws only its own stars.
    uint64_t starfieldNearAddress = 0;
    float    starfieldNearRadiusPc = 0.0f;
    int      starfieldNearBins     = 0;
    // RUNTIME ONLY: how far the observer is from the position the near stars were built at (pc, tier
    // frame); the shader subtracts it from their stored positions (Universe/NearStarGate.h).
    DVec3    starfieldNearShiftPc  = DVec3(0.0);
    double   starfieldNearDriftRad = 0.0;       // bound of the angle a star's direction moved since the build
                                       // blackbody gas, 1 = scattering-dominated hot plasma (bluer, milkier)

    // --- Procedural sky look (Shaders/FlatSpace/SkyModel.hlsli). Gains, 1 = as designed. ---
    float  skyStarGain     = 1.0f;
    float  skyGlowGain     = 1.0f;     // unresolved starlight (disk + bulge)
    float  skyDustGain     = 1.0f;     // dust optical depth multiplier
    float  skyNebulaGain   = 1.0f;     // emission nebulae + other galaxies

    // Exposure of the whole NIGHT SKY (stars, galactic glow, nebulae) relative to the sun
    // and the accretion disk, in photographic stops. Dust is an opacity and the sun is
    // not part of "the night sky", so neither is scaled.
    //   kRealisticSkyEV: the Sun (mag -26.7) outshines a mag 0 star by 10^(0.4*26.7) =
    //   4.8e10 in flux. Our sun disc is 600x scene white over a 0.53 deg disc, i.e. a
    //   flux of 600 * pi * (0.00463 rad)^2 = 0.040; a mag 0 star should therefore carry
    //   0.040 / 4.8e10 = 8e-13. The sky model gives it 3e-6 (tuned to look good), which
    //   is 3.6e6 = 2^21.8 too bright. Hence -22 stops.
    //   At the realistic value the stars are INVISIBLE next to a properly exposed disk or
    //   sun - exactly like real photographs of bright objects in space. 0 = the sky model
    //   as designed ("cinematic": everything visible at once, which no camera can do).
    static constexpr float kRealisticSkyEV = -22.0f;
    // The faintest pixel radiance a star is drawn for as a point: about 1e-3 of display white
    // (scene radiance 1 at exposure 0; 3/255 in sRGB). Fainter stars are summed into the
    // starfield's glow instead, with the same light (Starfield.hlsli, draw distance).
    static constexpr float kStarVisibleRadiance = 1.0e-3f;
    float  skyExposureEV   = kRealisticSkyEV;

    // --- Physical starfield (Shaders/FlatSpace/Starfield.hlsli; opt-in, replaces the
    // procedural sky above when on). Every point of light is a star with a position, a
    // luminosity and a temperature, from a seeded hash over all of space: the local
    // luminosity function in a galaxy model, with 3D dust. Brightness is physical: at
    // skyExposureEV == kRealisticSkyEV a star is exactly as bright as it would be.
    // Distances in parsecs come from the hole's mass (bhLog10SolarMass).
    bool   skyStarfield         = true;     // DEPRECATED, ignored: the generated sky is always the starfield
    int    starfieldSeed        = 1;
    float  starfieldGlowGain    = 1.0f;     // the summed light of the stars too far to draw one by one
    float  starfieldDustGain    = 1.0f;     // dust optical depth multiplier
    float  starfieldReach       = 6.0f;     // stars drawn one by one out to this many grid cells per band
                                            // (each band draws ~0.5 x 4/3 pi reach^3 stars: ~450 at 6,
                                            // ~6000 over the 14 bands; the rest is the summed glow)
    // Where the hole sits in the field, parsecs (move it to travel between the stars).
    float  starfieldPcX = 0.f, starfieldPcY = 0.f, starfieldPcZ = 0.f;

    // --- Nearby sun (an extended disc in the sky; Shaders/FlatSpace/SkyModel.hlsli::SkySun) ---
    bool   sunEnabled      = false;
    float  sunAzimuthDeg   = 158.0f;   // world azimuth (Z up), degrees. Default = upper right of the DEFAULT view
    float  sunElevationDeg = -4.0f;    // (camera at azimuth 0 looks toward azimuth 180, 17 deg downward)
    float  sunDiameterDeg  = 0.53f;    // angular DIAMETER; 0.53 = the Sun seen from Earth
    float  sunTempK        = 5772.0f;  // photosphere temperature (the Sun: 5772 K)
    float  sunRadiance     = 600.0f;   // disc-centre radiance (exposure choice; the real ratio to the night sky is ~1e9)

    // --- Companion star: a real BODY at a position near the hole (vs the sun above, which
    // is only a direction). Physical scale comes from the hole's mass in solar masses:
    // it fixes how big a star is in units of M and where tides destroy it.
    bool   starEnabled      = false;
    float  bhLog10SolarMass = 6.6f;     // log10(M_bh / M_sun); 6.6 ~ Sgr A* (4e6)
    float  starRadiusSolar  = 8.0f;     // stellar radius in solar radii (8 = a B star: big enough to SEE; a Sun is ~3 px)
    float  starTempK        = 15000.0f; // photosphere temperature
    float  starRadiance     = 400.0f;   // disc-centre radiance (exposure choice)
    float  starDistanceM    = 60.0f;    // distance from the hole, in M (clamped >= the tidal radius)
    float  starAzimuthDeg   = 174.0f;   // default = just behind and beside the hole in the default view
    float  starElevationDeg = -15.0f;

    // Stellar radius in units of M: R_sun = 6.957e8 m, G M_sun / c^2 = 1476.6 m.
    double StarRadiusM() const
    {
        return 6.957e8 * starRadiusSolar / (1476.6 * std::pow(10.0, static_cast<double>(bhLog10SolarMass)));
    }
    // Tidal disruption radius r_t = R_star (M_bh / M_star)^(1/3), in M. Stellar mass from
    // the main-sequence relation R ~ M^0.8 (so M_star ~ R^1.25 in solar units). Closer
    // than this the star is pulled apart; if r_t is inside the horizon (M_bh >~ 1e8
    // M_sun for a Sun-like star) it is swallowed whole instead.
    double StarTidalRadiusM() const
    {
        const double mStar = std::pow(static_cast<double>(starRadiusSolar), 1.25);
        const double mBh   = std::pow(10.0, static_cast<double>(bhLog10SolarMass));
        return StarRadiusM() * std::cbrt(mBh / (mStar > 1e-6 ? mStar : 1e-6));
    }
    // Closest physically allowed orbit: outside the tidal radius, the ISCO and the star's own size.
    double StarMinDistanceM() const
    {
        const double a = StarTidalRadiusM(), b = IscoRadius() / mass + StarRadiusM();
        return (a > b ? a : b) * 1.02;
    }

    // --- Solid scene object (Shaders/BlackHole/SceneObject.hlsl): an SDF shape, lit by the
    // sun and by the disk's glow. A PROP: a 2 M object next to Sgr A* would be ~12 million km
    // across; no rigid body is, but nothing forbids a prop from being seen correctly lensed.
    bool   objEnabled      = false;
    int    objShape        = 1;        // 0 sphere, 1 box, 2 torus, 3 capsule
    float  objHalfSizeM    = 1.6f;     // half-size in M
    float  objDistanceM    = 22.0f;    // from the hole, in M (kept outside the horizon + its own size)
    float  objAzimuthDeg   = 32.0f;    // default: in front of and beside the hole in the default view
    float  objElevationDeg = 7.0f;
    float  objSpinDeg      = 25.0f;
    float  objTiltDeg      = 20.0f;
    float  objColor[3]     = {0.78f, 0.80f, 0.84f};

    int    diskDebug = 0;                    // 0 normal, 1 = false-colour redshift factor g, 2 = relativistic shading off

    // Integrator controls
    int    maxSteps = 1024;                  // near-critical (photon-ring) rays orbit near r_ph at h ~ 0.05 M:
                                             // ~200 steps per orbit; 256 left n >= 2 ring pixels MAXED (black)
    double stepSize = 0.5;                   // initial affine-parameter step (units of M)
    int    ssaaSamples = 16;                 // MAX supersamples/pixel on detected edges
                                             // (adaptive: flat areas use a small baseline,
                                             // feature edges escalate up to this - tile/final path)

    // Sky source for escaped rays. true = the generated sky: the physical starfield
    // (Shaders/FlatSpace/Starfield.hlsli), evaluated per ray, resolution independent, stars stay
    // points under any lensing magnification. false = sample the cubemap (a loaded equirect/cube
    // file). The old procedural sky (SkyModel.hlsli SkyColorFull) is DEPRECATED and no longer
    // reached from here.
    bool   skyProcedural = true;

    // Helpers -------------------------------------------------------------

    // Outer event horizon: r_+ = M + sqrt(M^2 - a^2)
    double OuterHorizon() const
    {
        double disc = mass * mass - spin * spin;
        if (disc < 0.0) disc = 0.0;
        return mass + std::sqrt(disc);
    }

    // Influence sphere radius in world units.
    double InfluenceRadius() const
    {
        return mass * influenceMul;
    }

    // ISCO using Bardeen-Press-Teukolsky, for the disk's own orbit direction: prograde when it
    // turns with the spin (diskDirection * a > 0), retrograde otherwise. Continuous through a = 0.
    double IscoRadius() const
    {
        const double aRel = (diskDirection < 0 ? -spin : spin) / mass;
        double aStar = std::fabs(aRel);
        double oneMinusA2 = 1.0 - aStar * aStar;
        if (oneMinusA2 < 0.0) oneMinusA2 = 0.0;
        double cbrt1ma2 = std::cbrt(oneMinusA2);
        double Z1 = 1.0 + cbrt1ma2 * (std::cbrt(1.0 + aStar) + std::cbrt(1.0 - aStar));
        double Z2 = std::sqrt(3.0 * aStar * aStar + Z1 * Z1);
        // Prograde: 3 + Z2 - sqrt((3 - Z1)(3 + Z1 + 2*Z2)); retrograde: + sqrt(...).
        double arg = (3.0 - Z1) * (3.0 + Z1 + 2.0 * Z2);
        if (arg < 0.0) arg = 0.0;
        return mass * (3.0 + Z2 + (aRel >= 0.0 ? -1.0 : 1.0) * std::sqrt(arg));
    }
};

// --------------------------------------------------------------------------
// GpuBlackHole - std430/std140 compatible layout uploaded to the shader.
// Keep fields aligned to vec4 boundaries.
// --------------------------------------------------------------------------
struct GpuBlackHole
{
    Vec4 centerMass;        // xyz = center (world), w = mass M
    Vec4 spinAndRadii;      // x = a (spin), y = r_horizon, z = r_influence, w = r_isco
    Vec4 diskParams;        // x = enabled (sign = orbit direction: +1 counterclockwise, -1 clockwise, 0 off),
                            // y = inner, z = outer, w = diskDebug
    Vec4 integratorParams;  // x = stepSize, y = maxSteps, z = ssaaSamples, w = skyProcedural (0/1)
    Vec4 diskLook;          // x = peak temperature (K), y = emission scale, z = pattern contrast, w = opacity scale
    Vec4 diskLook2;         // x = shear winding, y = ring gap depth, z = photon ring gain, w = volume H/r (0 = sheet)
    Vec4 skyLook;           // x = star gain, y = glow gain, z = dust gain, w = nebula/galaxy gain
    Vec4 sunDirSize;        // xyz = unit direction, w = angular radius (rad), <= 0 = off
    Vec4 sunColor;          // rgb = disc-centre radiance
    Vec4 starPosRadius;     // xyz = position relative to the hole (world units), w = radius; w <= 0 = off
    Vec4 starColor;         // rgb = disc-centre radiance
    Vec4 objPosSize;        // xyz = position relative to the hole, w = half-size; <= 0 = off
    Vec4 objParams;         // x = shape, y = spin rad, z = tilt rad
    Vec4 objColor;          // rgb = albedo
    Vec4 diskLook3;         // x = volume plasma scattering 0..1, y = camera hover 0..1,
                            // z = camera velocity blend 0..1 (0 when there is no cameraVel), w = sky Doppler 0..1
    Vec4 camVel;            // camera 4-velocity u^mu (t, x, y, z), KS, hole-relative; x <= 0 = none
    Vec4 starfield0;        // x = parsecs per world unit, y = brightness gain, z = seed, w > 0.5 = on
    Vec4 starfield1;        // x = dust gain, y = glow gain, z = reach (cells), w = visibility limit sqrt(gain / eps)
    Vec4 starfieldOrigin;   // xyz = the hole's position in the field (pc), w = unused
    Vec4 starfieldNear;     // generated stars near the camera: x = radius pc (0 = off), y = bins per face side,
                            // z/w = low/high 32 bits of the buffer address (raw bits)
    Vec4 starfieldNearShift; // xyz = the observer's displacement from where the near stars were built (pc), w = bound of the drift of any star's direction (rad)
};
static_assert(sizeof(GpuBlackHole) == 336, "GpuBlackHole must be 21*vec4 (mirror: Shaders/BlackHole/BlackHoleCommon.hlsl)");

// The parameters as the change detection sees them: a copy with the runtime plumbing zeroed.
// The near-star buffer address (starfieldNear.zw) names a GPU buffer and moves between slots
// whenever the stars are rebuilt; the stars' content is already covered by starfieldOrigin
// (it moves with the camera), so an address-only difference is not a scene edit.
inline GpuBlackHole SceneChangeKey(GpuBlackHole g)
{
    g.starfieldNear.z = 0.f;
    g.starfieldNear.w = 0.f;
    return g;
}

inline GpuBlackHole ToGpu(const BlackHoleParams& p)
{
    GpuBlackHole g{};
    g.centerMass = Vec4(Vec3(p.center), static_cast<float>(p.mass));
    g.spinAndRadii = Vec4(
        static_cast<float>(p.spin),
        static_cast<float>(p.OuterHorizon()),
        static_cast<float>(p.InfluenceRadius()),
        static_cast<float>(p.IscoRadius()));
    g.diskParams = Vec4(
        p.diskEnabled ? (p.diskDirection < 0 ? -1.f : 1.f) : 0.f,
        static_cast<float>(p.diskInnerRadius),
        static_cast<float>(p.diskOuterRadius),
        static_cast<float>(p.diskDebug));
    g.integratorParams = Vec4(
        static_cast<float>(p.stepSize),
        static_cast<float>(p.maxSteps),
        static_cast<float>(p.ssaaSamples),
        p.skyProcedural ? 1.f : 0.f);
    g.diskLook  = Vec4(p.diskPeakTempK, p.diskEmission, p.diskContrast, p.diskOpacity);
    // Winding signed with the disk's orbit direction (Disk.hlsl).
    g.diskLook2 = Vec4(p.diskDirection < 0 ? -p.diskWinding : p.diskWinding, p.diskGapDepth, p.photonRingGain, std::max(p.diskThickness, 0.f));
    {
        const bool haveVel = p.cameraVel.x > 0.0 && std::isfinite(p.cameraVel.x) && std::isfinite(p.cameraVel.y)
                          && std::isfinite(p.cameraVel.z) && std::isfinite(p.cameraVel.w);
        const float velBlend = haveVel ? std::clamp(p.cameraVelocityBlend, 0.f, 1.f) : 0.f;
        g.diskLook3 = Vec4(std::clamp(p.diskScattering, 0.f, 1.f), std::clamp(p.cameraHover, 0.f, 1.f), velBlend,
                           std::clamp(p.skyDoppler, 0.f, 1.f));
        // Only uploaded when it is used, so a stale velocity never restarts the render.
        g.camVel = velBlend > 0.f ? Vec4(static_cast<float>(p.cameraVel.x), static_cast<float>(p.cameraVel.y),
                                         static_cast<float>(p.cameraVel.z), static_cast<float>(p.cameraVel.w))
                                  : Vec4(0.f);
    }
    {
        const float skyGain = std::exp2(p.skyExposureEV);
        g.skyLook = Vec4(p.skyStarGain * skyGain, p.skyGlowGain * skyGain, p.skyDustGain, p.skyNebulaGain * skyGain);
        if (p.skyProcedural)    // the generated sky IS the physical starfield
        {
            // 1 M = 1476.6 m x 10^log; 1 pc = 3.0857e16 m. World units are M / mass.
            const double pcPerM = 1476.6 * std::pow(10.0, static_cast<double>(p.bhLog10SolarMass)) / 3.0857e16;
            const double pcPerW = pcPerM / (p.mass > 0.0 ? p.mass : 1.0);
            const float  gain   = std::exp2(p.skyExposureEV - BlackHoleParams::kRealisticSkyEV);
            g.starfield0 = Vec4(static_cast<float>(pcPerW), gain,
                                static_cast<float>(static_cast<uint32_t>(p.starfieldSeed) & 0xffffffu), 1.f);
            // Stars whose pixel would stay below kStarVisibleRadiance are not drawn one by one
            // but summed into the glow, with the same light.
            g.starfield1 = Vec4(std::max(p.starfieldDustGain, 0.f), std::max(p.starfieldGlowGain, 0.f),
                                std::clamp(p.starfieldReach, 1.f, 8.f),
                                std::sqrt(gain / BlackHoleParams::kStarVisibleRadiance));
            g.starfieldOrigin = Vec4(static_cast<float>(p.starfieldPcX + p.starfieldObserverPc.x),
                                     static_cast<float>(p.starfieldPcY + p.starfieldObserverPc.y),
                                     static_cast<float>(p.starfieldPcZ + p.starfieldObserverPc.z), 0.f);
            if (p.starfieldNearAddress != 0 && p.starfieldNearRadiusPc > 0.f && p.starfieldNearBins > 0)
                g.starfieldNear = Vec4(p.starfieldNearRadiusPc, static_cast<float>(p.starfieldNearBins),
                                       std::bit_cast<float>(static_cast<uint32_t>(p.starfieldNearAddress & 0xffffffffu)),
                                       std::bit_cast<float>(static_cast<uint32_t>(p.starfieldNearAddress >> 32)));
            g.starfieldNearShift = Vec4(static_cast<float>(p.starfieldNearShiftPc.x),
                                        static_cast<float>(p.starfieldNearShiftPc.y),
                                        static_cast<float>(p.starfieldNearShiftPc.z),
                                        static_cast<float>(p.starfieldNearDriftRad));
        }
    }
    {
        const float az = p.sunAzimuthDeg * 0.017453293f, el = p.sunElevationDeg * 0.017453293f;
        const float radius = p.sunEnabled ? 0.5f * p.sunDiameterDeg * 0.017453293f : 0.0f;
        g.sunDirSize = Vec4(std::cos(el) * std::cos(az), std::cos(el) * std::sin(az), std::sin(el), radius);
        // Hue from the photosphere temperature, normalized to unit luminance so the
        // radiance slider means the same thing for a red dwarf and a blue giant.
        Vec3 c = BlackbodyToRGB(p.sunTempK);
        const float lum = c.x * 0.2126f + c.y * 0.7152f + c.z * 0.0722f;
        c = c * (p.sunRadiance / (lum > 1e-4f ? lum : 1e-4f));
        g.sunColor = Vec4(c.x, c.y, c.z, 0.f);
    }
    {
        const double dist = std::max(static_cast<double>(p.starDistanceM), p.StarMinDistanceM()) * p.mass;
        const float az = p.starAzimuthDeg * 0.017453293f, el = p.starElevationDeg * 0.017453293f;
        const float radius = p.starEnabled ? static_cast<float>(p.StarRadiusM() * p.mass) : 0.0f;
        g.starPosRadius = Vec4(static_cast<float>(dist) * std::cos(el) * std::cos(az),
                               static_cast<float>(dist) * std::cos(el) * std::sin(az),
                               static_cast<float>(dist) * std::sin(el), radius);
        Vec3 c = BlackbodyToRGB(p.starTempK);
        const float lum = c.x * 0.2126f + c.y * 0.7152f + c.z * 0.0722f;
        c = c * (p.starRadiance / (lum > 1e-4f ? lum : 1e-4f));
        g.starColor = Vec4(c.x, c.y, c.z, 0.f);
    }
    {
        // Nothing solid survives at the horizon: keep the whole object outside 1.5 r_+.
        const double dMin = 1.5 * p.OuterHorizon() / p.mass + 1.8 * p.objHalfSizeM;
        const double dist = std::max(static_cast<double>(p.objDistanceM), dMin) * p.mass;
        const float az = p.objAzimuthDeg * 0.017453293f, el = p.objElevationDeg * 0.017453293f;
        const float half = p.objEnabled ? static_cast<float>(p.objHalfSizeM * p.mass) : 0.0f;
        g.objPosSize = Vec4(static_cast<float>(dist) * std::cos(el) * std::cos(az),
                            static_cast<float>(dist) * std::cos(el) * std::sin(az),
                            static_cast<float>(dist) * std::sin(el), half);
        g.objParams  = Vec4(static_cast<float>(p.objShape), p.objSpinDeg * 0.017453293f,
                            p.objTiltDeg * 0.017453293f, 0.f);
        g.objColor   = Vec4(p.objColor[0], p.objColor[1], p.objColor[2], 0.f);
    }
    return g;
}

} // namespace bhr
