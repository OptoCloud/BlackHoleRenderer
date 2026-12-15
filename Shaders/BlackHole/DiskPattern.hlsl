// BlackHole/DiskPattern.hlsl - the procedural STRUCTURE of the (temporary, analytic)
// accretion disk: a gas density field over the equatorial plane. Shared by
//   * GeodesicKS.hlsl  - decides whether a plane crossing actually hits gas
//                        (stochastic transparency: wispy edges, gaps you can see
//                        the lensed sky through), and
//   * Disk.hlsl        - modulates the emission.
// A flat r-only disk reads as a plastic plate no matter how it is lit; nearly all of
// the "cinematic" look of a disk is this texture, sheared by differential rotation.
//
// Placeholder until the particle simulation supplies real fields.

#ifndef BLACKHOLE_DISK_PATTERN_HLSL
#define BLACKHOLE_DISK_PATTERN_HLSL

#include "../FlatSpace/SkyModel.hlsli"   // SkyFbm / SkyRidged / SkyNoise (seamless 3D noise)

// Azimuth in the frame wound up by Keplerian shear: Omega ~ r^-1.5, so any blob becomes a
// trailing spiral, tight near the hole and loose far out. Streaks (DiskDensityOct) and
// billows (DiskVolume.hlsl) MUST use the same one, or the billows unwind from the streaks.
// phi = atan2(y, x), rn = r / rInner, winding = diskLook2.x, signed with the orbit
// (negative for a clockwise disk, a < 0: the spiral is mirrored so it still trails).
float DiskShearAzimuth(float phi, float rn, float winding)
{
    return phi + winding * pow(rn, -1.5) + (winding < 0.0 ? -2.2 : 2.2) * log(rn);
}

// Gas density in [0,1] at equatorial position (x, y), radius r (all in units of M).
// look  = (unused, unused, pattern contrast, opacity scale)   [GpuBlackHole::diskLook]
// look2 = (shear winding, ring gap depth, -, -)               [GpuBlackHole::diskLook2]
// octStreaks / octFil: fractal octaves of the streaks (6) and the filaments (4). The gas
// march of the float32 preview / VR tracer asks for fewer (see DiskVolume.hlsl).
float DiskDensityOct(float x, float y, float r, float rInner, float rOuter, float4 look, float4 look2,
                     int octStreaks, int octFil)
{
    float rn  = r / max(rInner, 1e-3);
    float phi = atan2(y, x);                     // r >= rInner > 0, so never atan2(0,0)

    float u = DiskShearAzimuth(phi, rn, look2.x);    // the co-wound azimuth

    // Seamless in azimuth (noise sampled on a circle), strongly anisotropic: long
    // along the flow, thin across it -> concentric streaks and filaments.
    float3 q = float3(cos(u) * 2.3, sin(u) * 2.3, r * 1.15);
    float streaks = SkyFbm(q, octStreaks, 1201u);                          // ~[-1,1]
    float fil     = SkyRidged(float3(cos(u) * 5.5, sin(u) * 5.5, r * 3.1), octFil, 1213u);
    // Broad clumps / spiral arms (m = 2 mode with its own, looser winding).
    float arms    = 0.5 + 0.5 * cos(2.0 * (phi + 5.0 * log(rn)) + 3.0 * SkyNoise(float3(r * 0.35, 0.0, 7.0), 1217u));
    // Ring gaps: 1D noise in radius carves a few darker annuli.
    float rings   = SkyNoise(float3(r * 0.9, 3.3, 1.7), 1223u);
    float gaps    = 1.0 - saturate(look2.y) * smoothstep(0.25, 0.75, rings);

    float structured = saturate(0.50 + 0.95 * streaks + 0.30 * (fil - 0.5)) * gaps * lerp(0.65, 1.0, arms);
    float d = lerp(0.55, structured, saturate(look.z));   // contrast 0 = uniform gas

    // Edges: dense right up to the inner edge (the emission law handles the dimming
    // there), thinning into wisps over the outer third.
    float outer = 1.0 - smoothstep(0.62 * rOuter, rOuter, r);
    // Temperature already supplies the zero-torque inner boundary. A second
    // opacity fade needlessly removes the lensed emission just outside it.
    return saturate(d * (0.35 + 0.65 * outer) + 0.25 * outer) * outer;
}

float DiskDensity(float x, float y, float r, float rInner, float rOuter, float4 look, float4 look2)
{
    return DiskDensityOct(x, y, r, rInner, rOuter, look, look2, 6, 4);
}

// Probability that a ray crossing the plane here is stopped by the disk.
float DiskOpacity(float density, float r, float rOuter, float opacityScale)
{
    // Optically thick wherever there is appreciable gas; only the thin outer wisps
    // and the carved gaps let light through.
    return saturate(density * 2.6 * opacityScale);
}

// Deterministic [0,1) from a crossing position: each sub-sample crosses at a
// slightly different point, so this is effectively an independent draw per sample
// and the 4..16 samples per pixel resolve the transparency smoothly.
float DiskCoin(float x, float y)
{
    uint h = SkyHashU(asuint(x * 977.0) ^ SkyHashU(asuint(y * 1283.0) + 0x9E3779B9u));
    return float(h >> 8) * (1.0 / 16777216.0);
}

#endif // BLACKHOLE_DISK_PATTERN_HLSL
