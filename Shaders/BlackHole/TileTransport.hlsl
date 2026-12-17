// BlackHole/TileTransport.hlsl - the per-tile transport pass of the full render.
//
// Runs the full transport for every pixel of the tile:
//   Hamiltonian RK4 geodesic, absorb -> black,
//   escape -> sky at the lensed exit direction
//
// Output targets are FULL-FRAME storage images (not tile-local):
//   g_HdrColor  - RGBA16F raw HDR per pixel
//   g_HitMask   - R32_UINT packed (hit type, step count) for debug views
//   g_StepCount - R32_UINT raw step count for the heatmap debug view

// The final pass binds the imported-mesh BVH (set 3); see SceneMesh.hlsl.
#define BHR_SCENE_MESH 1

#include "../Common/Camera.hlsl"
#include "BlackHoleCommon.hlsl"
#include "GeodesicKS.hlsl"
#include "TetradKS.hlsl"
#include "WeakField.hlsl"
#include "Disk.hlsl"
#include "../FlatSpace/SkyModel.hlsli"
#include "TransportCommon.hlsl"

// Push constants of one traced unit (C++: PushTileInfo in TileRenderer.cpp). Declared in
// this file on purpose: sharing the struct by name through an include miscompiled in DXC.
struct PushTile
{
    uint offsetX;
    uint offsetY;
    uint tileWidth;
    uint tileHeight;
    uint frameWidth;
    uint frameHeight;
    uint tileIndex;
    uint totalTiles;
};

[[vk::push_constant]] PushTile tile;

// set 0: camera + full-frame outputs (classification is done inline now)
[[vk::binding(0, 0)]] ConstantBuffer<CameraData>                         camera;
[[vk::binding(1, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_HdrColor;
[[vk::binding(2, 0)]] [[vk::image_format("r32ui")]]   RWTexture2D<uint>   g_HitMask;
[[vk::binding(3, 0)]] [[vk::image_format("r32ui")]]   RWTexture2D<uint>   g_StepCount;
[[vk::binding(4, 0)]] [[vk::image_format("r32f")]]    RWTexture2D<float>  g_ClosestR;
[[vk::binding(5, 0)]] [[vk::image_format("r32ui")]]   RWTexture2D<uint>   g_SsaaCount;
[[vk::binding(6, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_EscapeDir;

// set 1: black hole UBO
[[vk::binding(0, 1)]] ConstantBuffer<GpuBlackHole>                       bh;

// set 2: sky cubemap
[[vk::binding(0, 2)]] TextureCube<float4>                                SkyCubemap;
[[vk::binding(0, 2)]] SamplerState                                       SkySampler;

// Hit mask packing: Codes.hlsli (HIT_*), included through GeodesicKS.hlsl.

// Result of tracing one (sub)sample.
struct TraceResult
{
    float3 color;      // final colour for non-sky outcomes; filled by ResolveSky for sky ones
    float  closestR;   // closest approach to the BH (the lensing-band signal)
    uint   hitKind;
    uint   steps;
    float3 escapeDir;  // lensed exit direction if escaped, else the straight ray dir
    uint   isSky;      // 1 = this sample sees the sky along escapeDir (colour still unresolved)
    float3 rayDir;     // the camera ray this sample was traced along
    float  sweep;      // angle swept around the hole (KSResult.sweep)
    float3 volColor;   // volumetric disk: radiance in front of the outcome (KSResult.volColor)
    float  volT;       // volumetric disk: transmittance to the outcome
    float  pT;         // conserved p_t of the camera ray (sky frequency shift g = 1 / pT)
};

// Trace one camera ray at the fractional pixel position samplePos. Sky-seeing
// outcomes are returned UNRESOLVED (isSky = 1, direction in escapeDir): the sky is
// sampled afterwards, once the pixel's footprint on the sky - and so the right mip
// level - is known. Sampling mip 0 here is what made the star field alias: a screen
// pixel covers ~10x10 texels of a 16k face, so a point sample either hits a star or
// misses it, and no affordable number of sub-samples averages that out.
TraceResult TracePixel(float2 samplePos, float2 res)
{
    TraceResult tr;
    tr.color = float3(0, 0, 0); tr.closestR = 1e30; tr.hitKind = HIT_OUTSIDE; tr.steps = 0; tr.sweep = 0.0;
    tr.isSky = 1u; tr.volColor = float3(0, 0, 0); tr.volT = 1.0; tr.pT = 1.0;

    float3 rayDir    = ReconstructWorldRayF(samplePos, res, camera.invViewProj);
    float3 rayOrigin = camera.positionWS;
    tr.escapeDir = rayDir; // default: straight-through direction (overwritten if escaped)
    tr.rayDir    = rayDir;
    float3 bhCenter  = BH_Center(bh);
    float  M = BH_Mass(bh), a = BH_Spin(bh);
    float  rH = BH_HorizonRadius(bh), rInf = BH_InfluenceRadius(bh);

    // Always integrate the full geodesic straight from the camera (no influence-
    // sphere cull / seed-at-entry). The escape radius is set safely BEYOND the
    // camera so the camera never starts on the escape boundary -- that knife-edge
    // is what flipped the whole lensed region to plain sky on a sub-degree orbit.
    // Far rays barely bend, so an ESCAPED ray's exit direction ~ rayDir and its
    // sky sample ~ the straight one; no feather/blend is needed (there is no cull
    // boundary to seam against). Re-introducing a cull is a later optimization.
    double3 startBH  = double3(rayOrigin - bhCenter);
    float   pixelRad = length(ReconstructWorldRayF(samplePos + float2(1.0, 0.0), res, camera.invViewProj) - rayDir);
    // The star is tested with at least about 0.75 px of radius at its distance from the camera.
    KSScene scene   = MakeKSScene(bh, 0.75 * pixelRad * length(bh.starPosRadius.xyz - float3(startBH)));
    double  rEscape = EscapeRadiusKS(startBH, bh, scene.starMinRadius);
    double4 P0 = GenerateCameraRayObsKS(startBH, rayDir, (double) M, (double) a, (double) bh.diskLook3.y,
                                        (double4) bh.camVel, (double) bh.diskLook3.z);
    tr.pT = (float) P0.x;

    // Far-passing rays: closed-form bending, good to a tenth of a pixel, instead
    // of the integrator. Far from the hole that is nearly every pixel, and the
    // integrator would otherwise spend its whole step budget just getting there.
    {
        float3 dir  = WeakFieldPhotonDirKS(startBH, P0, (double) M, (double) a);
        float3 bent = dir;
        float3 x0   = float3(startBH);
        float  alpha = WeakFieldDeflectionCore(M, a, x0, dir, WeakFieldAutoReach(bh, 0.1 * pixelRad, 0.0, scene.starMinRadius, x0), bent);
        if (alpha >= 0.0)
        {
            float r0   = length(x0);
            float cosT = dot(dir, -x0 / max(r0, 1e-6));
            tr.closestR  = cosT > 0.0 ? r0 * sqrt(max(1.0 - cosT * cosT, 0.0)) : r0;
            tr.hitKind   = HIT_ESCAPED;
            tr.escapeDir = bent;
            return tr;
        }
    }

    KSResult gr = IntegrateKS(
        startBH, P0, (double) M, (double) a, (double) rH, rEscape,
        (double) BH_StepSize(bh), BH_MaxSteps(bh),
        scene);

    tr.steps    = (uint) gr.steps;
    tr.closestR = (float) gr.closestR;
    tr.sweep    = gr.sweep;

    if (ShadeSurfaceOutcomeKS(gr, startBH, P0, bh, tr.color))
    {
        tr.hitKind = HIT_DISK;      // disk, object and star share one debug class
        tr.isSky   = 0u;
    }
    else if (gr.outcome == KS_ESCAPED)
    {
        tr.hitKind   = HIT_ESCAPED;
        tr.escapeDir = gr.escapeDir;
    }
    else if (gr.outcome == KS_ABSORBED) { tr.hitKind = HIT_ABSORBED; tr.isSky = 0u; }
    else if (gr.outcome == KS_VOLUME)    // opaque gas: everything is in volColor
    {
        tr.hitKind = HIT_DISK;
        tr.isSky   = 0u;
    }
    else // Budget exhausted: unknown radiance, never classify as capture.
    {
        tr.hitKind = HIT_MAXED;
        tr.isSky = 0u; // no fabricated straight-sky escape; hit-mask view marks it purple
    }

    // Volumetric disk: whatever the ray ended on is seen through the gas in front of it.
    // Sky outcomes are composited in main(), once the sky colour is resolved.
    tr.volColor = gr.volColor;
    tr.volT     = gr.volT;
    if (tr.isSky == 0u) tr.color = gr.volColor + gr.volT * tr.color;
    return tr;
}

// Sub-sample position inside the pixel, in [-0.5, 0.5)^2. Sample 0 is the pixel
// centre. The rest follow the R2 low-discrepancy sequence, rotated per pixel
// (Cranley-Patterson) so neighbouring pixels do not share a pattern. Unlike the
// independent random jitter this replaced, ANY prefix of the sequence covers the
// pixel evenly - 4 samples really are ~2x2 coverage - and the 16-sample escalation
// extends the same set instead of re-rolling it.
float2 SubSampleOffset(uint2 pixel, uint s)
{
    if (s == 0u) return float2(0.0, 0.0);
    // Full-avalanche hash (two rounds). The earlier one-round mix of
    // x*73856093 ^ y*19349663 left neighbouring ROWS with correlated rotations, which
    // showed up as a faint horizontal line pattern (period ~2.8 px) over the frame.
    uint h = SkyHashU(pixel.x + SkyHashU(pixel.y * 0x9E3779B9u + 0x7F4A7C15u));
    uint h2 = SkyHashU(h ^ 0x68BC21EBu);
    float2 rot = float2(h >> 16, h2 >> 16) / 65536.0;
    return frac(rot + float(s) * float2(0.7548776662, 0.5698402910)) - 0.5;
}

float SsaaLuma(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }

#define MAX_SUBSAMPLES 16
// Sweep (KSResult.sweep) beyond which a ray counts as near-critical: a direct image
// sweeps <~ pi, the n = 1 ring ~2 pi, the n = 2 ring ~4-5 pi (measured, a = 0.9).
// Conservative coverage trigger, not an exact image-order classification.
// Refine around long paths even if every pilot misses the luminous subring.
#define kRingSweep (3.0 * 3.14159265)

// Does sub-sample s see the same image of the sky as the centre sample c: both escape, both
// by the same path (closed-form weak field or the integrator), neither near the ring, about the
// same winding? Then the lens map between them is smooth and its Jacobian can be fitted.
bool SameSkyImage(TraceResult s, TraceResult c)
{
    return s.isSky != 0u && s.hitKind == c.hitKind && ((s.steps == 0u) == (c.steps == 0u))
        && s.sweep < kRingSweep && abs(s.sweep - c.sweep) < 0.5;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint2 localPixel = id.xy;
    if (localPixel.x >= tile.tileWidth || localPixel.y >= tile.tileHeight)
        return;

    uint2 globalPixel = localPixel + uint2(tile.offsetX, tile.offsetY);
    float2 res = float2(tile.frameWidth, tile.frameHeight);
    float2 pc  = float2(globalPixel) + 0.5;

    // ADAPTIVE antialiasing over the WHOLE frame. Every pixel takes a small
    // well-distributed baseline set; pixels whose sub-samples DISAGREE (shadow rim,
    // photon ring, disk silhouette) escalate to the full UI bundle. Two things are
    // antialiased by two different mechanisms:
    //   * GEOMETRY (which outcome a ray has, where it lands on the disk) - by
    //     sub-sampling, since only more geodesics can resolve it;
    //   * the SKY TEXTURE - by prefiltering: the sky is sampled at the mip level
    //     matching the footprint each sub-sample covers on the sky. That footprint
    //     is measured from the sub-samples' own escape directions, so it is right
    //     in lensed regions too (magnified near the Einstein ring -> sharper mip;
    //     the whole sky squeezed into the photon ring -> coarse mip, as it should).
    const uint kQuality = clamp((uint) BH_SsaaSamples(bh), 1u, (uint) MAX_SUBSAMPLES);
    const uint baseN    = min(kQuality, 4u);

    TraceResult smp[4]; // only pilot samples are retained, independent of the maximum quality
    uint total = 0u;
    [loop] for (uint s = 0u; s < baseN; ++s)
    {
        smp[s] = TracePixel(pc + SubSampleOffset(globalPixel, s), res);
        ++total;
    }
    TraceResult c = smp[0];

    // --- Sky footprint -> mip level ---
    // Angular size of one cubemap texel, and of this pixel with no lensing.
    uint skyW, skyH, skyMips;
    SkyCubemap.GetDimensions(0, skyW, skyH, skyMips);
    const float texelAngle = 1.5707963 / float(skyW);
    float3 d0 = ReconstructWorldRayF(pc, res, camera.invViewProj);
    float3 dX = ReconstructWorldRayF(pc + float2(1.0, 0.0), res, camera.invViewProj);
    float  pixelAngle = length(dX - d0);

    // Lensed footprint = unlensed pixel angle * local angular magnification of the
    // ray map, measured per sub-sample as (change in exit direction) / (change in
    // camera-ray direction) and averaged. A ratio, so it does not depend on where
    // the jitter happened to land inside the pixel.
    float stretchSum = 0.0;
    uint  skyCount = 0u, stretchCount = 0u;
    [loop] for (uint k = 0u; k < baseN; ++k)
    {
        if (smp[k].isSky == 0u) continue;
        ++skyCount;
        if (k == 0u || c.isSky == 0u) continue;
        // Denominator = the ACTUAL angle between the two camera rays, not the ideal
        // offset * pixelAngle. Ray directions come out of a float32 invViewProj with
        // row-structured quantization; against an ideal denominator that error stayed
        // in the ratio and printed faint horizontal lines over the whole sky. Against
        // the real rays it cancels exactly wherever there is no lensing (exit
        // direction == ray direction => ratio == 1).
        float rayDelta = length(smp[k].rayDir - c.rayDir);
        if (rayDelta < 1e-9) continue;
        stretchSum += length(smp[k].escapeDir - c.escapeDir) / rayDelta;
        ++stretchCount;
    }
    float stretch   = (stretchCount > 0u) ? stretchSum / float(stretchCount) : 1.0;
    float footprint = pixelAngle * stretch;
    const float trueFootprint = clamp(footprint, 0.12 * pixelAngle, 3.14159);
    // Never sharper than half the unlensed pixel (keeps magnified regions from
    // dropping to mip 0 and shimmering); each of N samples covers 1/N of the area.
    footprint = max(footprint, 0.5 * pixelAngle);
    float lodPixel = log2(max(footprint / texelAngle, 1.0));
    // Procedural sky: the same footprint, as the angular RADIUS one sub-sample covers.
    // It may go far below a pixel (unlike the texture LOD, there is nothing to run
    // out of): a magnified region then shows its stars smaller on the sky and so
    // BRIGHTER, which is exactly what lensing magnification does to point sources.
    float radBase = 0.5 * trueFootprint / sqrt(float(baseN));
    float lodBase  = clamp(lodPixel - 0.5 * log2(float(baseN)), 0.0, float(skyMips - 1u));

    // --- Physical starfield: once per pixel, through the lens map ---
    // Point stars sampled per sub-sample with a sub-pixel kernel do not conserve flux: a star's
    // brightness depends on where it falls among this pixel's (hashed, rotated) samples, so
    // stars strobe as the camera moves and bright ones trip the luma-spread escalation for
    // nothing. Instead, where every pilot sample sees the same image of the sky (all escape,
    // same path, no winding), the lens map is linear over the pixel: its Jacobian
    // J = d(escapeDir) / d(pixel) is fitted to the pilot samples by least squares and the stars
    // are evaluated once, at the centre sample's direction, each integrated over the pixel
    // through J (Starfield.hlsli SfKernel): flux conserved, magnification 1 / |det J|.
    // Elsewhere (rim, ring, mixed outcomes) the per-sample path below stays.
    bool        starsOnce = false;
    SfKernel    starK     = SfKernelPoint(c.escapeDir, 1.0);
    TraceResult xs        = c;      // a fifth sample, traced when the pilots lie nearly on one line
    bool        haveX     = false;
    if (bh.starfield0.w > 0.5 && baseN == 4u && c.isSky != 0u && c.sweep < kRingSweep
        && SameSkyImage(smp[1], c) && SameSkyImage(smp[2], c) && SameSkyImage(smp[3], c))
    {
        float2 fo[4];
        float3 fd[4];
        uint   nf = 3u;
        [unroll] for (uint k3 = 1u; k3 < 4u; ++k3)
        {
            fo[k3 - 1u] = SubSampleOffset(globalPixel, k3);
            fd[k3 - 1u] = smp[k3].escapeDir - c.escapeDir;
        }
        float a00 = 0.0, a01 = 0.0, a11 = 0.0;
        [unroll] for (uint k4 = 0u; k4 < 3u; ++k4)
        {
            a00 += fo[k4].x * fo[k4].x; a01 += fo[k4].x * fo[k4].y; a11 += fo[k4].y * fo[k4].y;
        }
        // About 1% of pixels have their three pilot offsets nearly on a line through the
        // centre (the per-pixel rotation wraps them): J would be blind across it. One more
        // sample of the same sequence always fixes that (the 4-offset determinant is >= 0.057).
        if (a00 * a11 - a01 * a01 < 2e-3)
        {
            xs    = TracePixel(pc + SubSampleOffset(globalPixel, 4u), res);
            haveX = true;
            fo[3] = SubSampleOffset(globalPixel, 4u);
            fd[3] = xs.escapeDir - c.escapeDir;
            if (SameSkyImage(xs, c))
            {
                nf = 4u;
                a00 += fo[3].x * fo[3].x; a01 += fo[3].x * fo[3].y; a11 += fo[3].y * fo[3].y;
            }
        }
        float adet = a00 * a11 - a01 * a01;
        if (adet >= 2e-3)
        {
            float3 bx = float3(0, 0, 0), by = float3(0, 0, 0);
            [loop] for (uint k5 = 0u; k5 < nf; ++k5) { bx += fd[k5] * fo[k5].x; by += fd[k5] * fo[k5].y; }
            float3 jx = (bx * a11 - by * a01) / adet;
            float3 jy = (by * a00 - bx * a01) / adet;
            // Linear over the pixel? The fit's rms residual must stay below ~1.5% of a pixel step.
            float res2 = 0.0;
            [loop] for (uint k6 = 0u; k6 < nf; ++k6)
            {
                float3 e = fd[k6] - jx * fo[k6].x - jy * fo[k6].y;
                res2 += dot(e, e);
            }
            float ok;
            starK     = SfKernelPixel(jx, jy, SF_PIXEL_SIGMA, ok);
            starsOnce = ok > 0.5 && res2 < 1.3e-4 * float(nf) * (dot(jx, jx) + dot(jy, jy));
        }
    }
    float3 starsPx = float3(0, 0, 0);
    if (starsOnce)
        starsPx = c.volT * SampleStarfieldPixelKS(c.escapeDir, starK, bh, c.pT);

    float3 acc = float3(0, 0, 0);
    float  lmin = 1e30, lmax = 0.0;
    bool   hitVaries = false;
    bool   nearCritical = false;
    bool   anyMaxed = false;
    [loop] for (uint r = 0u; r < baseN; ++r)
    {
        float3 col = smp[r].color;
        if (smp[r].isSky != 0u)
        {
            // A real branch: a ternary would evaluate the whole starfield in both arms.
            float3 sky;
            if (starsOnce) sky = SampleSunShiftedKS(smp[r].escapeDir, radBase, bh, smp[r].pT);
            else           sky = SampleSkyShiftedKS(SkyCubemap, SkySampler, smp[r].escapeDir, radBase, lodBase, bh, smp[r].pT);
            col = smp[r].volColor + smp[r].volT * sky;
        }
        acc += col;
        float l = SsaaLuma(col);
        lmin = min(lmin, l); lmax = max(lmax, l);
        if (smp[r].hitKind != c.hitKind) hitVaries = true;
        if (smp[r].hitKind == HIT_MAXED) anyMaxed = true;
        if (smp[r].sweep > kRingSweep) nearCritical = true;
    }

    uint next = baseN;          // the next sub-sample index of the sequence
    if (haveX)                  // the extra fit sample counts as a sub-sample like any other
    {
        float3 col = xs.color;
        if (xs.isSky != 0u)
        {
            float3 sky;
            if (starsOnce) sky = SampleSunShiftedKS(xs.escapeDir, radBase, bh, xs.pT);
            else           sky = SampleSkyShiftedKS(SkyCubemap, SkySampler, xs.escapeDir, radBase, lodBase, bh, xs.pT);
            col = xs.volColor + xs.volT * sky;
        }
        acc += col;
        float l = SsaaLuma(col);
        lmin = min(lmin, l); lmax = max(lmax, l);
        if (xs.hitKind != c.hitKind) hitVaries = true;
        if (xs.hitKind == HIT_MAXED) anyMaxed = true;
        if (xs.sweep > kRingSweep) nearCritical = true;
        ++total;
        ++next;
    }

    // Edge = differing ray outcomes OR a large relative luma spread within the
    // pixel. Relative test so it works across the HDR range (bright disk/stars).
    // With the sky prefiltered, a plain star field no longer trips this - it used
    // to escalate nearly every pixel of the frame to the full bundle.
    //
    // Near-critical = some sub-sample wound more than ~1.5 times around the hole: the
    // pixel sits in the thin band hugging the shadow edge where the higher-order photon
    // rings (n >= 2) live. Each ring is ~e^-pi (~1/23) the width of the one outside it,
    // so the n = 2 ring is a small fraction of a pixel: the 4 baseline samples usually
    // ALL miss it, agree with each other, and the pixel would never escalate. Stopping
    // on "the samples agree" is then a biased estimator (it reads 0 exactly when the
    // thin bright feature fell between the samples), which is what rendered those
    // rings dotted and too dim. The band is a few pixels wide, so this is cheap.
    bool edge = hitVaries || nearCritical || (lmax - lmin) > 0.08 * (lmax + 0.5);
    if (edge && kQuality > next)
    {
        float lodFull = clamp(lodPixel - 0.5 * log2(float(kQuality)), 0.0, float(skyMips - 1u));
        float radFull = 0.5 * trueFootprint / sqrt(float(kQuality));
        [loop] for (uint e = next; e < kQuality; ++e)
        {
            TraceResult t = TracePixel(pc + SubSampleOffset(globalPixel, e), res);
            if (t.hitKind == HIT_MAXED) anyMaxed = true;
            float3 tc = t.color;
            if (t.isSky != 0u)
            {
                float3 sky;
                if (starsOnce) sky = SampleSunShiftedKS(t.escapeDir, radFull, bh, t.pT);
                else           sky = SampleSkyShiftedKS(SkyCubemap, SkySampler, t.escapeDir, radFull, lodFull, bh, t.pT);
                tc = t.volColor + t.volT * sky;
            }
            acc += tc;
            ++total;
        }
    }
    float3 color = acc / float(total) + starsPx;

    g_HdrColor[globalPixel]   = float4(color, 1.0);
    g_HitMask[globalPixel]    = c.hitKind | (anyMaxed ? HIT_FLAG_SUB_MAXED : 0u);
    g_StepCount[globalPixel]  = c.steps;
    g_ClosestR[globalPixel]   = c.closestR;
    g_SsaaCount[globalPixel]  = total;
    // Raw direction (range [-1,1] per component); Tonemap.hlsl does the
    // *0.5+0.5 color-encode for display so this buffer stays reusable data,
    // same pattern as g_ClosestR storing raw distance rather than a heatmap.
    g_EscapeDir[globalPixel]  = float4(c.escapeDir, 1.0);
}
