// Post/PostCommon.hlsli - what every effect shares: the flare emitter and ghost structs,
// PostParams (the per-frame settings the per-pixel math reads) and the clamped image read.
// Part of the shared post-process source (PostShared.hlsli includes every part), compiled
// by C++ and DXC; rules in PostCompat.hlsli. Pure ASCII.

#ifndef POST_COMMON_HLSLI
#define POST_COMMON_HLSLI

#include "Post/PostConstants.hlsli"

// The GPU reads FlareEmitter and FlareGhost from structured buffers, so their layout obeys
// Vulkan's storage-buffer rules (Shader-Conventions.md): the float3 first (it may not cross
// a 16-byte boundary), the float2 at an offset of 8, the size a multiple of 16.

// One bright source feeding the flare. uv is screen-space [0,1]; color is the
// exposure-applied integrated FLUX of the blob; lum its luminance; radius the blob's RMS
// extent in frame-height units.
struct FlareEmitter
{
    float3 color  PP_INIT(F3(0.0f));
    float  lum    PP_INIT(0.0f);
    float2 uv     PP_INIT(F2(0.0f));
    float  radius PP_INIT(0.0f);
    float  pad0   PP_INIT(0.0f);
};

// One ghost, precomputed from the lens model (frame-independent): the aperture iris
// imaged through one reflective interface pair.
struct FlareGhost
{
    float3 tint      PP_INIT(F3(1.0f));
    float  axial     PP_INIT(0.0f);  // axial placement factor along source->center axis
    float  radius    PP_INIT(0.0f);  // ghost radius in uv (fraction of frame height)
    float  intensity PP_INIT(0.0f);  // relative two-bounce reflectance in [0,1] (energy, NOT radiance)
    float  softness  PP_INIT(0.1f);  // edge softness as a fraction of the radius (defocus)
    float  ring      PP_INIT(0.0f);  // 0 = evenly filled iris, 1 = bright rim / dim center
    float  chroma    PP_INIT(0.0f);  // lateral chromatic aberration: R/B radius scale +-chroma
    float  pad0      PP_INIT(0.0f);
    float  pad1      PP_INIT(0.0f);
    float  pad2      PP_INIT(0.0f);
};

// --------------------------------------------------------------------------
// PostParams: the settings the per-pixel math reads, flat 4-byte scalars (bools as uint),
// one per frame. Field meanings: PostProcessSettings.
// --------------------------------------------------------------------------
struct PostParams
{
    float exposureEV;
    uint  tonemap;
    float gamma;
    uint  bloomEnable;
    uint  bloomMode;
    float bloomThreshold;
    float bloomKnee;
    float bloomIntensity;
    float bloomScatter;
    uint  flareEnable;
    float flareIntensity;
    int   apertureBlades;
    float apertureRotation;
    float apertureRoundness;
    float apertureCurvature;
    uint  diffractionEnable;
    float diffractionScale;
    float diffractionStrength;
    uint  ghostsEnable;
    float ghostStrength;
    uint  ghostSource;
    float anamorphicStreak;
    float streakLength;
    uint  grainEnable;
    float grainStrength;
    float grainClump;
    float grainChroma;
    uint  grainSeed;
    uint  frameIndex;
    float lateralCA;
    float vignette;
    float vignetteFovYDeg;
    uint  sensorNoiseEnable;
    float sensorGain;
    float sensorReadNoise;
    float stressRadiation;
    float stressTidalCA;
    float stressThermal;
    float stressLink;
    uint  glitchStyle;
    uint  tidalAxisEnable;
    float tidalAxisAngle;
    uint  stressSeed;
    float stressDose;
    float stressTidalPeak;
    float displayHeadroom;   // peak / paper white of an HDR display; 0 or 1 = SDR (ApplyTonemap)
    uint  pad1;
    uint  pad2;
};

// --------------------------------------------------------------------------
// Image access helpers.
// --------------------------------------------------------------------------
PP_FN float4 ImgLoadClamped(PostImg img, int x, int y, int w, int h)
{
    x = x < 0 ? 0 : (x > w - 1 ? w - 1 : x);
    y = y < 0 ? 0 : (y > h - 1 ? h - 1 : y);
    return ImgLoad(img, x, y, w);
}

#endif // POST_COMMON_HLSLI
