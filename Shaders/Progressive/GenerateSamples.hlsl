// Progressive/GenerateSamples.hlsl - Build the per-frame compact sample list.
//
// One thread per pixel. Each thread evaluates a density threshold (using an
// interleaved gradient noise offset by the frame index) and, if the pixel
// should be traced this frame, atomically appends its packed index to the
// compact sample list SSBO.
//
// Outputs:
//   - g_SampleList[0..count-1]   = packed pixel indices
//   - g_SampleCountBuf[0]        = sample count (atomic counter)
//   - g_SampleCountBuf[1..3]     = VkDispatchIndirectCommand (written by
//                                  FixupIndirect after GenerateSamples)

// The weak-field split starts from the photon's own direction (the camera ray in the
// moving observer's frame), which needs the Kerr-Schild ray setup; single precision is
// plenty for a direction.
#define KS_FP32 1
#define double  float
#define double3 float3
#define double4 float4

#include "../Common/Random.hlsl"
#include "../Common/Camera.hlsl"
#include "../BlackHole/BlackHoleCommon.hlsl"
#include "../BlackHole/TetradKS.hlsl"
#include "../BlackHole/WeakField.hlsl"
#include "../BlackHole/SkyLookup.hlsl"
#include "Foveation.hlsli"
#include "../FlatSpace/CockpitMask.hlsli"

struct Push
{
    uint  width;
    uint  height;
    uint  frameIndex;
    float density;           // [0, 1]; fraction of pixels to sample
    uint  resetAccum;        // 1 when camera just invalidated
    uint  maxSamples;        // cap on the sample list size
    float weakFieldB;        // weak-field split: > 0 fixed threshold impact parameter (M),
                             // < 0 automatic (quarter-pixel accuracy, |value| the floor), 0 off
    float nearDensity;       // with the split: fraction of the INTEGRATED rays traced per frame
    uint  maskWidth;         // hidden-area mask size (VR): 0 = no mask
    uint  maskHeight;
    float fovInnerDeg;       // density falloff off the view axis (Foveation.hlsli)
    float fovWidthDeg;
    float fovEdge;           // density factor at the edge; >= 1 = off
    float fovAxisX;          // the view axis, world space, unit
    float fovAxisY;
    float fovAxisZ;
    float cullPt;            // redshift cull: rays with p_t above it are black; <= 0 = off
};

[[vk::push_constant]] Push pc;

[[vk::binding(0, 0)]] RWStructuredBuffer<uint>                         g_SampleList;
[[vk::binding(1, 0)]] RWStructuredBuffer<uint>                         g_SampleCountBuf;
[[vk::binding(2, 0)]] [[vk::image_format("r32ui")]] RWTexture2D<uint>  g_SampleMap;   // 0 = unsampled this frame

// Weak-field split (pc.weakFieldB > 0, used by VR). This pass then also SHADES
// the rays that pass far from the hole (closed-form bending + one sky lookup)
// and appends only the rays that need the geodesic integrator to the list.
// The split has to happen here, before compaction: skipping rays inside the
// transport shader saves nothing, because the idle threads still occupy the
// hardware thread groups of the few that integrate.
[[vk::binding(3, 0)]] ConstantBuffer<CameraData>                          camera;
[[vk::binding(4, 0)]] ConstantBuffer<GpuBlackHole>                        bh;
[[vk::binding(5, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_AccumColor;
[[vk::binding(6, 0)]] TextureCube<float4>                                 SkyCubemap;
[[vk::binding(7, 0)]] SamplerState                                        SkySampler;

// Hidden-area mask (VR): one bit per pixel of the eye's full view, row-major, 32 pixels
// per uint; a set bit is a pixel the headset's lenses never show. The traced frame may
// be smaller than the mask (the governor scales it): a pixel maps by its position in the
// image. Such a pixel is resolved black here and never traced.
[[vk::binding(8, 0)]] StructuredBuffer<uint>                              g_HiddenMask;

bool PixelHidden(uint2 px)
{
    if (pc.maskWidth == 0xffffffffu) return BehindConsole(px, pc.width, pc.height);
    if (pc.maskWidth == 0u)
        return false;
    // The mask pixel under this pixel's centre: floor((px + 0.5) * mask / frame).
    uint mx = min(((2u * px.x + 1u) * pc.maskWidth) / (2u * pc.width), pc.maskWidth - 1u);
    uint my = min(((2u * px.y + 1u) * pc.maskHeight) / (2u * pc.height), pc.maskHeight - 1u);
    uint bit = my * pc.maskWidth + mx;
    return (g_HiddenMask[bit >> 5] >> (bit & 31u) & 1u) != 0u;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= pc.width || id.y >= pc.height)
        return;

    uint2 px = id.xy;

    if (PixelHidden(px))
    {
        g_AccumColor[px] = float4(0.0, 0.0, 0.0, 1.0);
        g_SampleMap[px]  = 1u;          // resolved: Reconstruct copies it through
        return;
    }

    // Clear this frame's sample-mask bit.
    g_SampleMap[px] = 0;

    // Foveation (VR): the density factor of this pixel's angle off the view axis.
    bool  foveated = pc.fovEdge < 1.0;
    float fovea    = 1.0;
    if (foveated)
    {
        float3 ray   = ReconstructWorldRayF(float2(px) + 0.5, float2(pc.width, pc.height), camera.invViewProj);
        float  angle = degrees(acos(clamp(dot(ray, float3(pc.fovAxisX, pc.fovAxisY, pc.fovAxisZ)), -1.0, 1.0)));
        fovea = FoveationFactor(angle, pc.fovInnerDeg, pc.fovWidthDeg, pc.fovEdge);
    }

    float density = pc.density;
    if (pc.weakFieldB != 0.0)
    {
        float2 res    = float2(pc.width, pc.height);
        float3 rayDir = ReconstructWorldRayF(float2(px) + 0.5, res, camera.invViewProj);
        float  pixelAngle = SkyPixelAngle(float2(px), rayDir, res, camera.invViewProj);
        float  skyRad = 0.5 * pixelAngle;
        float3 x0     = camera.positionWS - BH_Center(bh);
        float  M      = BH_Mass(bh), a = BH_Spin(bh);
        float4 P0     = GenerateCameraRayObsKS(x0, rayDir, M, a, bh.diskLook3.y, bh.camVel, bh.diskLook3.z);
        // Redshifted below visibility whatever it hits (BlackHole/RedshiftCull.h).
        if (pc.cullPt > 0.0 && (float) P0.x > pc.cullPt)
        {
            g_AccumColor[px] = float4(0.0, 0.0, 0.0, 1.0);
            g_SampleMap[px]  = 1u;
            return;
        }
        float3 dir    = WeakFieldPhotonDirKS(x0, P0, M, a);
        float3 bent   = dir;
        // skyRad is half a pixel: the automatic threshold holds the error to a quarter.
        // The star radius the tracer tests with (SparseTransport: 0.75 px at the star's distance).
        float  starMin = 1.5 * skyRad * length(bh.starPosRadius.xyz - x0);
        float  alpha  = WeakFieldDeflection(bh, x0, dir, pc.weakFieldB, FoveatedTolerance(0.5 * skyRad, fovea),
                                            starMin, bent);
        if (alpha >= 0.0)
        {
            float  skyLod = SkyPixelLod(SkyCubemap, pixelAngle);
            float  skyFoot = skyRad;
            SkyFootprintKS((float) P0.x, skyFoot, skyLod);
            float3 c = SampleSkyShiftedKS(SkyCubemap, SkySampler, bent, skyFoot, skyLod, bh, (float) P0.x);
            g_AccumColor[px] = float4(c, 1.0);
            g_SampleMap[px]  = 1u;      // resolved: Reconstruct copies it through
            return;
        }
        density = pc.nearDensity;       // an integrated ray: thin these, not the far field
    }

    // Fewer of the rays that are left, away from the view centre.
    if (foveated)
        density = FoveatedDensity(density, fovea);

    // Full density with nothing shortcut: every pixel is sampled, so the list is just the pixels
    // in order and needs no compaction (and no atomic). Not with a mask: hidden pixels would
    // leave holes in that list.
    // Nor with foveation: the density then differs from pixel to pixel.
    if (density >= 1.0 && pc.weakFieldB == 0.0 && pc.maskWidth == 0u && !foveated)
    {
        uint direct = px.y * pc.width + px.x;
        if (direct < pc.maxSamples)
        {
            g_SampleList[direct] = (px.y << 16) | (px.x & 0xFFFFu);
            g_SampleMap[px] = 1u;
        }
        if (px.x == 0u && px.y == 0u)
            g_SampleCountBuf[0] = min(pc.width * pc.height, pc.maxSamples);
        return;
    }

    // Decide whether to sample this pixel.
    float rnd = InterleavedGradientNoise(px, pc.frameIndex);
    bool  sampleThisFrame = rnd < density;

    // Append to the compact list with ONE atomic per wave instead of one per pixel: the wave
    // counts its sampling lanes, its first lane reserves that many slots, and each lane takes
    // the slot given by its rank among them. (The per-pixel InterlockedAdd on a single counter
    // was the most expensive part of a dense frame; the list also comes out in wave order, which
    // keeps neighbouring pixels together for the transport pass.)
    uint waveCount = WaveActiveCountBits(sampleThisFrame);
    uint waveBase  = 0u;
    if (waveCount > 0u)
    {
        if (WaveIsFirstLane())
            InterlockedAdd(g_SampleCountBuf[0], waveCount, waveBase);
        waveBase = WaveReadLaneFirst(waveBase);
    }
    if (!sampleThisFrame)
        return;

    uint slot = waveBase + WavePrefixCountBits(sampleThisFrame);
    if (slot >= pc.maxSamples)
        return;

    uint packed = (px.y << 16) | (px.x & 0xFFFFu);
    g_SampleList[slot] = packed;
    g_SampleMap[px] = 1u;
}
