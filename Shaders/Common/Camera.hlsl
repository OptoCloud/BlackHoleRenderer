// Common/Camera.hlsl - Shared camera data and ray reconstruction utilities.

#ifndef COMMON_CAMERA_HLSL
#define COMMON_CAMERA_HLSL

struct CameraData {
    float4x4 view;
    float4x4 proj;
    float4x4 invView;
    float4x4 invProj;
    float4x4 viewProj;
    float4x4 invViewProj;
    float3   positionWS;
    float    time;
    float2   resolution;
    float    nearPlane;
    float    farPlane;
};

// World-space ray direction through a fractional pixel position samplePos (e.g.
// float2(pixel) + 0.5 + jitter; adaptive supersampling uses the jitter).
float3 ReconstructWorldRayF(float2 samplePos, float2 resolution, float4x4 invViewProj)
{
    float2 uv = samplePos / resolution;
    float2 ndc = uv * 2.0 - 1.0;
    ndc.y = -ndc.y; // Vulkan Y-flip
    float4 worldNear = mul(invViewProj, float4(ndc, 0.0, 1.0));
    float4 worldFar  = mul(invViewProj, float4(ndc, 1.0, 1.0));
    worldNear /= worldNear.w;
    worldFar  /= worldFar.w;
    return normalize(worldFar.xyz - worldNear.xyz);
}

// The ray through the centre of pixel `pixel`.
float3 ReconstructWorldRay(uint2 pixel, float2 resolution, float4x4 invViewProj)
{
    return ReconstructWorldRayF(float2(pixel) + 0.5, resolution, invViewProj);
}

// Angular spacing of adjacent pixel centres. Use the unjittered direction
// even when the transport sample itself is jittered.
float SkyPixelAngle(float2 pixel, float3 centre, float2 resolution, float4x4 invViewProj)
{
    return length(ReconstructWorldRayF(pixel + float2(1.5, 0.5), resolution, invViewProj) - centre);
}

// Sky cubemap mip level whose texels match ONE UNLENSED screen pixel.
// For the single-sample paths (preview, flat-space sky, analytic shadow): sampling
// mip 0 of a 16k face from a 1080p frame skips ~10x10 texels per pixel, so stars
// flicker in and out as the camera moves. (The final transport pass measures the
// true lensed footprint instead; see TileTransport.hlsl.)
float SkyPixelLod(TextureCube<float4> sky, float pixelAngle)
{
    uint w, h, mips;
    sky.GetDimensions(0, w, h, mips);
    float  texelAngle = 1.5707963 / float(w);
    return clamp(log2(max(pixelAngle / texelAngle, 1.0)), 0.0, float(mips - 1u));
}

#endif // COMMON_CAMERA_HLSL
