// Progressive/SparseTransport.hlsl - Per-sample ray transport.
//
// Dispatched indirectly from GenerateSamples / FixupIndirect. Each thread reads one
// packed pixel index from the compact sample list, builds the camera ray for the chosen
// observer, integrates the null geodesic from the camera (same integrator, disk, gas,
// star and object code as the full render, in fp64 or, through SparseTransportF32.hlsl,
// in fp32) and writes the HDR colour to g_AccumColor.

#include "../Common/Camera.hlsl"
#include "../BlackHole/BlackHoleCommon.hlsl"
#include "../BlackHole/GeodesicKS.hlsl"
#include "../BlackHole/TetradKS.hlsl"
#include "../BlackHole/Disk.hlsl"
#include "../FlatSpace/SkyModel.hlsli"
#include "../BlackHole/TransportCommon.hlsl"

// Preview step budget: the sparse path is the
// optimized preview, so cap the FP64 geodesic at a low step count for
// responsiveness. Geometry is identical to the final tile path - only the step
// budget differs (the preview must converge to the same image as the full render).
#define PREVIEW_MAX_STEPS 192       // default when the host sends no override
#define PREVIEW_STEPS_LIMIT 4096     // hard bound on the override

struct PushTransport
{
    uint  width;
    uint  height;
    uint  maxSamples;
    uint  pad3;
    float jitterX;
    float jitterY;
    uint  pad1;
    uint  previewSteps; // > 0: step cap override (<= PREVIEW_STEPS_LIMIT)
    uint  frameIndex;
    uint  pad0;
};

[[vk::push_constant]] PushTransport pc;

// set 0: camera + sample list + accum targets
[[vk::binding(0, 0)]] ConstantBuffer<CameraData>                          camera;
[[vk::binding(1, 0)]] StructuredBuffer<uint>                              g_SampleList;
[[vk::binding(2, 0)]] StructuredBuffer<uint>                              g_SampleCountBuf;
[[vk::binding(3, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_AccumColor;

// set 1: black hole UBO
[[vk::binding(0, 1)]] ConstantBuffer<GpuBlackHole> bh;

// set 2: sky cubemap (sampled image, binding 0) + sampler (binding 1)
[[vk::binding(0, 2)]] TextureCube<float4> SkyCubemap;
[[vk::binding(1, 2)]] SamplerState        SkySampler;

[numthreads(64, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID)
{
    uint idx = tid.x;
    uint count = g_SampleCountBuf[0];
    if (idx >= count || idx >= pc.maxSamples)
        return;

    uint packed = g_SampleList[idx];
    uint2 px = uint2(packed & 0xFFFFu, (packed >> 16) & 0xFFFFu);
    if (px.x >= pc.width || px.y >= pc.height)
        return;

    // Camera ray in world space.
    float2 res = float2(pc.width, pc.height);
    float3 rayDir = ReconstructWorldRayF(float2(px) + 0.5 + float2(pc.jitterX, pc.jitterY),
                                         res, camera.invViewProj);
    float3 rayOrigin = camera.positionWS;

    float3 bhCenter = BH_Center(bh);
    float  M        = BH_Mass(bh);
    float  a        = BH_Spin(bh);
    float  rH       = BH_HorizonRadius(bh);
    float  rInf     = BH_InfluenceRadius(bh);

    // Baseline sky sample for the unbent ray.
    float  skyLod = SkyPixelLod(SkyCubemap, float2(px) + 0.5, res, camera.invViewProj);
    float  skyRad = 0.5 * length(ReconstructWorldRayF(float2(px) + float2(1.5, 0.5), res, camera.invViewProj)
                                 - ReconstructWorldRayF(float2(px) + 0.5, res, camera.invViewProj));
    // NOTE: sky lookups below use real branches, not `cond ? a : b`. HLSL evaluates
    // both arms of a ternary, and the procedural sky is the most expensive thing a
    // typical ray does, so a ternary paid for it even with the texture sky selected.
    // (There was also an unbent-ray sky sample here that every outcome overwrote.)
    float3 color = float3(0.0, 0.0, 0.0);

    // Always integrate the full geodesic straight from the camera (no influence-
    // sphere cull / seed-at-entry). Escape radius is set safely BEYOND the camera
    // so the camera never starts on the escape boundary -- that knife-edge flipped
    // the whole lensed region to plain sky on a sub-degree orbit. Far rays barely
    // bend, so an ESCAPED ray's exit direction ~ rayDir and its sky sample ~
    // skyStraight; no feather is needed. This is the preview path, so the FP64
    // integrator is capped at a low step budget for responsiveness.
    double3 startBH = double3(rayOrigin - bhCenter);
    // The star is tested with at least about 0.75 px of radius at its distance from the camera.
    KSScene scene   = MakeKSScene(bh,
        0.75 * length(ReconstructWorldRayF(float2(px) + float2(1.5, 0.5), res, camera.invViewProj)
                      - ReconstructWorldRayF(float2(px) + 0.5, res, camera.invViewProj))
             * length(bh.starPosRadius.xyz - float3(startBH)));
    double  rEscape = EscapeRadiusKS(startBH, bh, scene.starMinRadius);

    double4 P0 = GenerateCameraRayObsKS(startBH, rayDir, (double) M, (double) a, (double) bh.diskLook3.y,
                                        (double4) bh.camVel, (double) bh.diskLook3.z);

    int previewSteps = min(BH_MaxSteps(bh), PREVIEW_MAX_STEPS);
    if (pc.previewSteps > 0u)
        previewSteps = min((int) pc.previewSteps, PREVIEW_STEPS_LIMIT);
    KSResult gr = IntegrateKS(
        startBH, P0,
        (double) M, (double) a,
        (double) rH, rEscape,
        (double) BH_StepSize(bh),
        previewSteps,
        scene);

    //   DISK     -> shaded disk crossing
    //   ESCAPED  -> sky along the bent exit direction
    //   ABSORBED -> pure black (ray fell into the horizon)
    //   MAXED    -> black: the ray ran out of steps, its radiance is unknown. Like the
    //               full render, the preview does not invent a straight-through sky.
    if (ShadeSurfaceOutcomeKS(gr, startBH, P0, bh, color))
    {
        // disk sheet, scene object or companion star (TransportCommon.hlsl)
    }
    else if (gr.outcome == KS_ESCAPED)
    {
        // The rays are jittered a sub-pixel amount each frame (anti-aliasing by accumulation).
        // The physical starfield is points about a quarter of a pixel wide: sampled at a
        // different offset every frame their brightness swings several-fold, so they blink
        // wherever the preview traces (inside the influence radius) and are steady outside it
        // (pixel-centre rays). Undo the jitter in the star lookup: the exit direction is moved
        // by the amount the jitter moved the camera ray, so the stars are sampled at the pixel
        // centre like the rest of the sky. Exact where the lensing is weak, close elsewhere.
        float3 skyDir = (float3) gr.escapeDir;
        if (bh.starfield0.w > 0.5)
        {
            float3 centreDir = ReconstructWorldRayF(float2(px) + 0.5, res, camera.invViewProj);
            skyDir = normalize(skyDir + (centreDir - rayDir));
        }
        color = SampleSkyShiftedKS(SkyCubemap, SkySampler, skyDir, skyRad, skyLod, bh, (float) P0.x);
    }
    else if (gr.outcome == KS_ABSORBED || gr.outcome == KS_VOLUME)
    {
        color = float3(0.0, 0.0, 0.0);   // KS_VOLUME: opaque gas, all of it in volColor below
    }
    else // MAXED
    {
        color = float3(0.0, 0.0, 0.0); // unresolved, not a physical capture or escape
    }

    // Volumetric disk: the outcome is seen through the gas in front of it.
    color = gr.volColor + gr.volT * color;

    g_AccumColor[px] = float4(color, 1.0);
}
