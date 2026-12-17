// Tests/SkyCostBody.hlsli - one pixel grid of the sky pass for cost measurement (see
// Tests/TestGpuSkyCost.cpp). The wrappers SkyCost*.hlsl define SF_COST_* macros (switching parts
// of StarfieldSky off, Starfield.hlsli) before including this file.
//
// Each thread does what SkyTrace.hlsl does for one pixel of a 90 degree view of a camera moving
// with gamma at `lookAngle` from its view axis: aberration, the pixel footprint scaled by the
// frequency ratio, then StarfieldSky. The grid is a subsample of the full resolution image
// (stride px apart); the neighbour for the footprint is taken at the full resolution.

#include "../FlatSpace/Starfield.hlsli"
#include "../FlatSpace/SkyAberration.hlsli"

[[vk::binding(0, 0)]] RWStructuredBuffer<float4> Out;

struct PushConstants
{
    uint   gridW;
    uint   gridH;
    uint   stride;       // full-resolution pixels per grid step
    uint   fullW;        // full-resolution width (height = fullW * 9 / 16)
    float  gamma;
    float  lookAngle;    // angle between the view axis and the velocity (0 = looking ahead)
    uint   originMode;   // 0 solar neighbourhood (hole at the origin), 1 towards the galactic centre, 2 high above the disc
    uint   seed;
    float4 nearStars;    // as GpuBlackHole.starfieldNear (radius pc, bins, address lo, hi); x = 0: none
};

[[vk::push_constant]] PushConstants pc;

float3 PixelDir(float2 px)
{
    float  aspect = 16.0 / 9.0;
    float2 ndc    = (px + 0.5) / float2(pc.fullW, pc.fullW / aspect) * 2.0 - 1.0;
    return normalize(float3(ndc.x, -ndc.y / aspect, 1.0));       // tan(45 deg) = 1 half-width
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= pc.gridW || id.y >= pc.gridH)
        return;
    float2 px   = float2(id.xy * pc.stride);
    float3 camDir = PixelDir(px);
    float3 rayDir = camDir;
    float3 vel  = float3(sin(pc.lookAngle), 0.0, cos(pc.lookAngle));   // velocity direction in the camera frame
    float  skyG = 1.0;
    if (pc.gamma > 1.0)
        rayDir = SkyAberrate(camDir, vel, pc.gamma, 1.0, skyG);
    float3 dx     = PixelDir(px + float2(1.0, 0.0)) - camDir;
    float  skyRad = SkyRadiusKS(0.5 * length(dx), skyG);

    float3 origin = pc.originMode == 1 ? SkyCentre() * 8100.0 : (pc.originMode == 2 ? SkyPole() * 20000.0 : float3(0.0, 0.0, 0.0));
    float3 c = float3(0.0, 0.0, 0.0);
#ifndef SKYCOST_EMPTY
    c = StarfieldSky(origin, rayDir, skyRad, float4(1.0, 1.0, float(pc.seed), 1.0),
                     float4(1.0, 1.0, 6.0, sqrt(1.0 / 1.0e-3)), pc.nearStars, float4(0, 0, 0, 0), skyG);
#else
    c = rayDir * skyRad;
#endif
    // Written only when the light is not a finite number (never): the compiler must keep the
    // computation, and the 32 MB of output would otherwise cost more than the sky (host memory).
    if (!(dot(c, c) < 1.0e30))
        Out[id.y * pc.gridW + id.x] = float4(c, skyRad);
}
