// BlackHole/AnalyticShadow.hlsl - GPU analytic Kerr shadow + photon ring.
//
// Drop-in alternative to TileTransport (identical bindings + push constants) that
// renders the analytic track's natural output WITHOUT integrating a geodesic to
// the horizon: per pixel it extracts the conserved (lambda, eta) from the camera
// ray and classifies it from the radial quartic R(r):
//   * captured (no exterior turning point) -> black (the shadow)
//   * scattered (turning point r4 > horizon) -> shaded by r4 (the photon ring)
//
// Originally a GPU port of the CPU analytic Kerr preview tool and elliptic-integral
// track (both since removed from the tree; this shader is now self-contained).
// FP64 throughout. HLSL double intrinsics are limited to sqrt, so we avoid acos
// (work with mu = cos(theta) = z/r) and the cubic root solver (classify by a
// polynomial-only sign-change scan of R(r)) - only +,-,*,/,sqrt on doubles.

#include "../Common/Camera.hlsl"
#include "BlackHoleCommon.hlsl"
#include "GeodesicKS.hlsl"
#include "TetradKS.hlsl"
#include "Disk.hlsl"
#include "../FlatSpace/SkyModel.hlsli"
#include "TransportCommon.hlsl"     // SampleSkyKS: the same sky as the tracer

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

[[vk::binding(0, 0)]] ConstantBuffer<CameraData>                         camera;
[[vk::binding(1, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_HdrColor;
[[vk::binding(2, 0)]] [[vk::image_format("r32ui")]]   RWTexture2D<uint>   g_HitMask;
[[vk::binding(3, 0)]] [[vk::image_format("r32ui")]]   RWTexture2D<uint>   g_StepCount;
[[vk::binding(4, 0)]] [[vk::image_format("r32f")]]    RWTexture2D<float>  g_ClosestR;
[[vk::binding(5, 0)]] [[vk::image_format("r32ui")]]   RWTexture2D<uint>   g_SsaaCount;
[[vk::binding(6, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_EscapeDir;
[[vk::binding(0, 1)]] ConstantBuffer<GpuBlackHole>                       bh;
[[vk::binding(0, 2)]] TextureCube<float4>                                SkyCubemap;
[[vk::binding(0, 2)]] SamplerState                                       SkySampler;


// Radial potential R(r) = r^4 + (a^2 - lam^2 - eta) r^2 + 2 M C r - a^2 eta,
// C = (lam - a)^2 + eta. Pure polynomial - exact in FP64.
double RadialPotentialA(double M, double a, double lam, double eta, double r)
{
    double C = (lam - a) * (lam - a) + eta;
    double r2 = r * r;
    return r2 * r2 + (a * a - lam * lam - eta) * r2 + 2.0 * M * C * r - a * a * eta;
}

// Warm photon-ring ramp (parity with the CPU tool). Float math is fine here.
float3 Ramp(float t)
{
    t = saturate(t);
    float r = saturate(1.20 * t - 0.05);
    float g = saturate(1.40 * t * t - 0.10);
    float b = saturate(0.6 * sin(3.14159265 * t) + 0.15 * t);
    return float3(r, g, b);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint2 localPixel = id.xy;
    if (localPixel.x >= tile.tileWidth || localPixel.y >= tile.tileHeight)
        return;
    uint2 globalPixel = localPixel + uint2(tile.offsetX, tile.offsetY);
    float2 res = float2(tile.frameWidth, tile.frameHeight);

    float3 rayDir   = ReconstructWorldRay(globalPixel, res, camera.invViewProj);
    float3 bhCenter = BH_Center(bh);
    double M = (double) BH_Mass(bh);
    double a = (double) BH_Spin(bh);

    double3 startBH = double3(camera.positionWS - bhCenter);

    // Background sky (unlensed) frames the hole: the sky the tracer uses (cubemap,
    // procedural or starfield), with the pixel's footprint for its filtering.
    float  skyLod = SkyPixelLod(SkyCubemap, float2(globalPixel) + 0.5, res, camera.invViewProj);
    float  skyRad = 0.5 * length(ReconstructWorldRayF(float2(globalPixel) + float2(1.5, 0.5), res, camera.invViewProj)
                                 - ReconstructWorldRayF(float2(globalPixel) + 0.5, res, camera.invViewProj));
    float3 sky = SampleSkyKS(SkyCubemap, SkySampler, rayDir, skyRad, skyLod, bh);

    // Camera ray -> covariant momentum; normalize to future-directed (E > 0).
    // The same observer as the numerical tracer (hover blend and flight velocity), or the
    // analytic shadow would be drawn for a different camera.
    double4 P0 = GenerateCameraRayObsKS(startBH, rayDir, M, a, (double) bh.diskLook3.y,
                                        (double4) bh.camVel, (double) bh.diskLook3.z);
    if (BH_DiskDebug(bh) != 2)
        sky = SkyDopplerKS(sky, P0[0] > 0.0 ? (float) (1.0 / P0[0]) : 0.0, bh.diskLook3.w);
    double E = -P0[0];
    if (E < 0.0) { P0 = -P0; E = -P0[0]; }

    float3 color = sky;
    uint   hitKind = HIT_OUTSIDE;
    float  closestRVal = 1e30;

    if (abs(E) > 1e-12) // ratios remain valid for the past-directed camera momentum
    {
        double lambda = (startBH.x * P0[2] - startBH.y * P0[1]) / E;

        double r0  = KerrRadiusKS(startBH, a);
        double mu0 = startBH.z / r0;            // cos(theta)

        // Central-difference d(mu)/dl and d(r)/dl via two RK4 steps.
        double hcd = 1e-3;
        double4 Xp = double4(0.0, startBH.x, startBH.y, startBH.z), Pp = P0;
        double4 Xm = Xp, Pm = P0;
        RK4StepKS(Xp, Pp, M, a,  hcd);
        RK4StepKS(Xm, Pm, M, a, -hcd);
        double rP = KerrRadiusKS(Xp.yzw, a), rM = KerrRadiusKS(Xm.yzw, a);
        double muP = Xp[3] / rP, muM = Xm[3] / rM;
        double dmudl = (muP - muM) / (2.0 * hcd);
        double drdl  = (rP - rM)   / (2.0 * hcd);

        // eta from the angular potential, written via mu (no acos):
        //   (dtheta/dtau_E1)^2 = (Sigma/E)^2 (dmu/dl)^2 / (1 - mu^2)
        //   eta = (dtheta/dtau_E1)^2 - mu^2 ( a^2 - lambda^2/(1 - mu^2) )
        double sin2 = 1.0 - mu0 * mu0;
        if (sin2 < 1e-9) sin2 = 1e-9;
        double Sigma0 = r0 * r0 + a * a * mu0 * mu0;
        double dThdTauE1sq = (Sigma0 / E) * (Sigma0 / E) * (dmudl * dmudl) / sin2;
        double eta = dThdTauE1sq - mu0 * mu0 * (a * a - lambda * lambda / sin2);

        // Classify from R(r): scan inward from the camera for the outermost
        // turning point (sign change + -> 0). None down to the horizon and an
        // inward-moving ray => captured (shadow).
        double rPlus = M + SqrtKS(max(0.0, M * M - a * a));
        double rLo   = rPlus * 1.0005;
        double rCam  = r0;
        const int N = 512;
        double rTurn = -1.0;
        double rPrev = rCam;
        double fPrev = RadialPotentialA(M, a, lambda, eta, rCam);
        [loop]
        for (int s = 1; s <= N; ++s)
        {
            double rr = rCam + (rLo - rCam) * (double(s) / double(N));
            double ff = RadialPotentialA(M, a, lambda, eta, rr);
            if (fPrev > 0.0 && ff <= 0.0)
            {
                // Bisect [rr, rPrev] for the turning point.
                double lo = rr, hi = rPrev;
                [loop] for (int it = 0; it < 50; ++it)
                {
                    double mid = 0.5 * (lo + hi);
                    double fm = RadialPotentialA(M, a, lambda, eta, mid);
                    if ((fm <= 0.0)) lo = mid; else hi = mid;
                }
                rTurn = 0.5 * (lo + hi);
                break;
            }
            rPrev = rr; fPrev = ff;
        }

        if (rTurn > 0.0)
        {
            // Scattered: shade by periapsis (small r4 -> bright photon ring).
            float t = saturate((6.0 - (float) rTurn) / 5.0);
            color = Ramp(t);
            hitKind = HIT_ESCAPED;
            closestRVal = (float) rTurn;
        }
        else if (drdl < 0.0)
        {
            // Inward with no turning point -> captured.
            color = float3(0.0, 0.0, 0.0);
            hitKind = HIT_ABSORBED;
            closestRVal = (float) rPlus;
        }
        else
        {
            color = sky * 0.5;
            hitKind = HIT_OUTSIDE;
        }
    }

    g_HdrColor[globalPixel]  = float4(color, 1.0);
    g_HitMask[globalPixel]   = hitKind;
    g_StepCount[globalPixel] = 0u;
    g_ClosestR[globalPixel]  = closestRVal;
    g_SsaaCount[globalPixel] = 1u;
    // The analytic track doesn't compute a lensed exit direction (it
    // classifies by periapsis, not by integrating to an escape point), so
    // this just keeps the binding live with the straight ray direction.
    g_EscapeDir[globalPixel] = float4(rayDir, 1.0);
}
