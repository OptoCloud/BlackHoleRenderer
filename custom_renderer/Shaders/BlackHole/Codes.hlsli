// BlackHole/Codes.hlsli - integer codes shared by the shaders, the C++ tests and (by
// hand) Tests/shadow_check.py. Plain #defines only, so both DXC and a C++ compiler can
// include this file. Renumbering one here renumbers it everywhere at once.

#ifndef BLACKHOLE_CODES_HLSLI
#define BLACKHOLE_CODES_HLSLI

// How a traced ray ended (KSResult::outcome, GeodesicKS.hlsl).
#define KS_ABSORBED 0
#define KS_ESCAPED  1
#define KS_MAXED    2   // ran out of steps: radiance unknown
#define KS_DISK     3   // thin disk sheet
#define KS_STAR     5   // the companion star (a sphere at a real position)
#define KS_OBJECT   6   // the solid scene object (SceneObject.hlsl)
#define KS_VOLUME   7   // faded out inside the volumetric disk (transmittance < VOL_T_MIN)

// Per-pixel hit kind in the full render's hit mask (low byte of g_HitMask / hitMask.Y).
#define HIT_OUTSIDE   0u
#define HIT_ABSORBED  1u
#define HIT_ESCAPED   2u
#define HIT_MAXED     3u
#define HIT_DISK      4u   // disk, scene object and star share this class
#define HIT_KIND_MASK 0xFFu
// Flag OR-ed on top of the centre sample's kind: SOME sub-sample of the pixel exhausted
// its step budget (and so contributed black to the average). The kind alone describes
// only the centre ray; a dimmed photon-ring pixel can hide this.
#define HIT_FLAG_SUB_MAXED 0x100u

#endif // BLACKHOLE_CODES_HLSLI
