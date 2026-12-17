// Tests/ShaderTests.hlsl - GPU test harness kernels (Tests/TestGpuShaders.cpp).
//
// Calls the SHIPPED Kerr-Schild functions (the same headers TileTransport and
// SparseTransport include) so the tests check the code that actually renders,
// on the GPU, with its real double-precision behaviour. Each thread runs one test
// case: it reads 4 double4 inputs and writes up to 8 double4 outputs; the C++ test
// does all the checking against independent formulas.
//
// The kernel is selected by pushConsts.test (TEST_* in TestCodes.hlsli, shared with the C++).

// Per-thread knobs of the integrator, read through macros GeodesicKS.hlsl leaves open:
// the step-cap factor (TEST_DISKCROSS) and the Hamiltonian drift tolerance (TEST_REJECT).
// The renderer's values are the defaults here too, so every other kernel is unchanged.
#ifdef KS_FP32
#define TEST_DEFAULT_H_TOL 3e-5
#else
#define TEST_DEFAULT_H_TOL 1e-8
#endif
static double g_stepScale = 1.0;
static double g_hTol      = TEST_DEFAULT_H_TOL;
#define KS_STEP_SCALE g_stepScale
#define KS_H_TOL      g_hTol
static int    g_bisections = 10;
#define KS_CROSS_BISECTIONS g_bisections
static int    g_attempts = 0;          // RK4 attempts of the integrator (TEST_INTEGRATE, TEST_REJECT o2.x)
#define KS_ON_ATTEMPT() (++g_attempts)
static int g_captureChecks = 0;
#define KS_ON_CAPTURE_CHECK() (++g_captureChecks)

#include "../BlackHole/GeodesicKS.hlsl"
#include "../BlackHole/TetradKS.hlsl"
#include "../BlackHole/WeakField.hlsl"
#include "../BlackHole/SkyDoppler.hlsli"
#include "../FlatSpace/SkyAberration.hlsli"
#include "../FlatSpace/Starfield.hlsli"
#include "../BlackHole/PilotJacobian.hlsli"

#include "TestCodes.hlsli"

#define IN_STRIDE  4u
#define OUT_STRIDE 8u

struct TestPush
{
    uint test;
    uint count;
    uint pad0;
    uint pad1;
};

[[vk::push_constant]] TestPush pushConsts;
// The buffers are always float64 (the C++ side reads and writes doubles). The kernels use
// `double`, which ShaderTestsF32.hlsl redefines to float to test the single-precision
// build of the same code (the one the preview and VR run).
[[vk::binding(0, 0)]] StructuredBuffer<float64_t4>   g_In;
[[vk::binding(1, 0)]] RWStructuredBuffer<float64_t4> g_Out;

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint i = id.x;
    if (i >= pushConsts.count)
        return;

    double4 in0 = (double4) g_In[i * IN_STRIDE + 0];
    double4 in1 = (double4) g_In[i * IN_STRIDE + 1];
    double4 in2 = (double4) g_In[i * IN_STRIDE + 2];
    double4 in3 = (double4) g_In[i * IN_STRIDE + 3];

    double4 o0 = double4(0, 0, 0, 0);
    double4 o1 = double4(0, 0, 0, 0);
    double4 o2 = double4(0, 0, 0, 0);
    double4 o3 = double4(0, 0, 0, 0);
    double4 o4 = double4(0, 0, 0, 0);
    double4 o5 = double4(0, 0, 0, 0);
    double4 o6 = double4(0, 0, 0, 0);
    double4 o7 = double4(0, 0, 0, 0);

    if (pushConsts.test == TEST_EVAL)
    {
        // in0 = (pos, M), in1 = P (covariant), in2.x = a
        double3 pos = in0.xyz;
        double  M   = in0.w;
        double  a   = in2.x;
        KSPoint k   = EvalKS(pos, M, a);
        double4 dX = double4(0, 0, 0, 0);
        double4 dP = double4(0, 0, 0, 0);
        RhsKS(pos, in1, M, a, dX, dP);
        o0 = double4(HamiltonianKS(pos, in1, M, a), k.r, k.f, 0.0);
        o1 = k.l_up;
        o2 = k.l_dn;
        o3 = dX;
        o4 = dP;
    }
    else if (pushConsts.test == TEST_RK4)
    {
        // in0 = (pos, M), in1 = P, in2 = (a, h, nSteps, 0)
        double  M = in0.w;
        double  a = in2.x;
        double  h = in2.y;
        int     n = (int) in2.z;
        double4 X = double4(0.0, in0.xyz);
        double4 P = in1;
        double  maxH = abs(HamiltonianKS(X.yzw, P, M, a));
        double  rMin = KerrRadiusKS(X.yzw, a);
        [loop] for (int s = 0; s < n; ++s)
        {
            RK4StepKS(X, P, M, a, h);
            maxH = max(maxH, abs(HamiltonianKS(X.yzw, P, M, a)));
            rMin = min(rMin, KerrRadiusKS(X.yzw, a));
        }
        o0 = X;
        o1 = P;
        o2 = double4(maxH, HamiltonianKS(X.yzw, P, M, a), rMin, 0.0);
    }
    else if (pushConsts.test == TEST_CAMRAY)
    {
        // in0 = (pos, M), in1 = (worldDir, a), in2.x = hover (0 = slice-normal observer),
        // in2.y = camera velocity blend, in3 = camera 4-velocity u^mu (only used when in2.y > 0)
        double3 pos = in0.xyz;
        double  M   = in0.w;
        double  a   = in1.w;
        double4 P   = GenerateCameraRayObsKS(pos, (float3) in1.xyz, M, a, in2.x, in3, in2.y);
        KSPoint k   = EvalKS(pos, M, a);
        double4 Z   = CameraObserverKS(k, pos, M, a, in2.x, in3, in2.y);
        double4 dX = double4(0, 0, 0, 0);
        double4 dP = double4(0, 0, 0, 0);
        RhsKS(pos, P, M, a, dX, dP);
        o0 = P;
        o1 = Z;
        o2 = dX;
        o3 = double4(HamiltonianKS(pos, P, M, a), DotG(k, Z, dX), DotG(k, Z, Z), 0.0);
    }
    else if (pushConsts.test == TEST_TETRAD)
    {
        // in0 = (pos, M), in1.x = a
        double  a = in1.x;
        KSPoint k = EvalKS(in0.xyz, in0.w, a);
        double4 u = ZamoFromK(k);
        Tetrad  t = BuildTetradKS(k, u);
        o0 = t.e[0];
        o1 = t.e[1];
        o2 = t.e[2];
        o3 = t.e[3];
        o4 = u;
    }
    else if (pushConsts.test == TEST_INTEGRATE)
    {
        // in0 = (pos, M), in1 = P, in2 = (a, rHorizon, rEscape, hInit), in3 = (maxSteps, diskInner, diskOuter, 0)
        KSScene scene = (KSScene) 0;
        scene.diskOn = in3.z > 0.0;
        scene.diskInner = in3.y;
        scene.diskOuter = in3.z;
        scene.diskLook.w = 10.0;
        KSResult r = IntegrateKS(in0.xyz, in1, in0.w, in2.x, in2.y, in2.z, in2.w, (int) in3.x, scene);
        o0 = double4((double) r.outcome, (double) r.steps, r.closestR, (double) r.sweep);
        o1 = double4((double3) r.escapeDir, 0.0);
        o2 = double4((double) g_attempts, (double) g_captureChecks, r.diskR, 0.0);
    }
    else if (pushConsts.test == TEST_REDSHIFT)
    {
        // in0 = (M, a, rc, orbit direction +-1), in1 = P (any covariant momentum at the plane point x = sqrt(rc^2+a^2))
        double  M   = in0.x;
        double  a   = in0.y;
        double  rc  = in0.z;
        double3 pos = double3(SqrtKS(rc * rc + a * a), 0.0, 0.0);
        double4 P   = in1;
        double  E   = -P[0];
        double  lambda = (pos.x * P[2] - pos.y * P[1]) / E;
        o0 = double4(DiskRedshift(M, a, lambda, E, rc, in0.w), VolumeRedshift(pos, P, rc, M, a, in0.w), lambda, E);
    }
    else if (pushConsts.test == TEST_WEAKFIELD)
    {
        // in0 = (pos, M), in1 = P (covariant), in2.x = a. The direction is the shipped
        // WeakFieldPhotonDirKS (the photon's coordinate velocity), as the renderers call it.
        float3 dir  = WeakFieldPhotonDirKS(in0.xyz, in1, in0.w, in2.x);
        float3 bent = dir;
        float  alpha = WeakFieldDeflectionCore((float) in0.w, (float) in2.x, (float3) in0.xyz, dir, 0.0, bent);
        o0 = double4((double3) bent, (double) alpha);
        o1 = double4((double3) dir, 0.0);
    }
    else if (pushConsts.test == TEST_DISKCROSS)
    {
        // in0 = (pos, M), in1 = P (covariant), in2 = (a, rHorizon, rEscape, hInit),
        // in3 = (crossing bisections, step cap scale, disk inner, disk outer); negative bisections
        // = that many, with the drift tolerance 0 so every retry is rejected. The thin disk is
        // fully opaque (opacity scale 10 saturates it), prograde. The drift test never rejects, so
        // the steps are exactly the scaled caps. o0 = (outcome, steps, crossing
        // radius, sweep); o1 = (DiskRedshift at that radius, lambda = L_z / E, E, 0). The
        // ray's L_z and E are conserved, so lambda and E come from the start (the camera ray is
        // past-directed, the signs of ShadeSurfaceOutcomeKS).
        KSScene sc = (KSScene) 0;
        sc.diskOn    = true;
        sc.diskDir   = 1.0;
        sc.diskInner = in3.z;
        sc.diskOuter = in3.w;
        sc.diskLook  = float4(0.0, 0.0, 0.0, 10.0);
        g_stepScale  = in3.y;
        g_hTol       = in3.x < 0.0 ? 0.0 : 1e30;
        g_bisections = (int) abs(in3.x);
        KSResult r = IntegrateKS(in0.xyz, in1, in0.w, in2.x, in2.y, in2.z, in2.w, 20000, sc);
        double E      = in1[0];
        double lambda = -(in0.x * in1[2] - in0.y * in1[1]) / E;
        double g      = r.outcome == KS_DISK ? DiskRedshift(in0.w, in2.x, lambda, E, r.diskR, 1.0) : 0.0;
        o0 = double4((double) r.outcome, (double) r.steps, r.diskR, (double) r.sweep);
        o1 = double4(g, lambda, E, 0.0);
    }
    else if (pushConsts.test == TEST_REJECT)
    {
        // in0 = (pos, M), in1 = P, in2 = (a, rHorizon, rEscape, hInit), in3 = (maxSteps, drift
        // tolerance, step cap scale, 0). The hole alone, as TEST_INTEGRATE, with the drift
        // tolerance replaced (and the caps scaled, so a forced rejection stays cheap).
        KSScene nothing = (KSScene) 0;
        g_hTol = in3.y;
        g_stepScale = in3.z;
        KSResult r = IntegrateKS(in0.xyz, in1, in0.w, in2.x, in2.y, in2.z, in2.w, (int) in3.x, nothing);
        o0 = double4((double) r.outcome, (double) r.steps, r.closestR, (double) r.sweep);
        o1 = double4((double3) r.escapeDir, 0.0);
        o2 = double4((double) g_attempts, 0.0, 0.0, 0.0);
    }
    else if (pushConsts.test == TEST_CAPTURE)
    {
        // in0 = (pos, M), in1 = P (covariant), in2 = (a, rHorizon, 0, 0)
        o0 = double4(GuaranteedCaptureKS(in0.xyz, in1, in0.w, in2.x, in2.y) ? 1.0 : 0.0, 0.0, 0.0, 0.0);
    }
    else if (pushConsts.test == TEST_SCALAR)
    {
        // in0.x = x for SqrtKS, in1 = (pos, a) for KerrRadiusKS
        o0 = double4(SqrtKS(in0.x), KerrRadiusKS(in1.xyz, in1.w), 0.0, 0.0);
    }
    else if (pushConsts.test == TEST_STATICG)
    {
        // in0 = (pos, M), in1 = (a, E, 0, 0). o0.x = g
        o0 = double4(StaticEmitterRedshiftKS(in0.xyz, in0.w, in1.x, in1.y), 0.0, 0.0, 0.0);
    }
    else if (pushConsts.test == TEST_SKYDOPPLER)
    {
        // in0 = (rgb, g), in1.x = strength. o0 = (shifted rgb, fitted colour temperature)
        float3 c = (float3) in0.xyz;
        o0 = double4((double3) SkyDopplerKS(c, (float) in0.w, (float) in1.x), (double) SkyColourTemperature(c));
    }

    else if (pushConsts.test == TEST_STARFIELD)
    {
        // in0 = (ray direction, footprint rad), in1 = (observer pc, seed). o0 = (rgb, 0)
        // 256 nearby directions per input, so the dispatch is GPU-bound rather than transfer-bound.
        float3 dir0 = normalize((float3) in0.xyz);
        float3 c = float3(0.0, 0.0, 0.0);
        [loop] for (int k = 0; k < 256; ++k)
        {
            float3 dir = normalize(dir0 + float3(0.00021, -0.00013, 0.00017) * float(k));
            c += StarfieldSky((float3) in1.xyz, dir, (float) in0.w, float4(1.0, 1.0, (float) in1.w, 1.0),
                              float4(1.0, 1.0, 6.0, 0.0), float4(0.0, 0.0, 0.0, 0.0));
        }
        o0 = double4((double3) c, 0.0);
    }
    else if (pushConsts.test == TEST_NEARSTAR)
    {
        // in0 = (ray direction, footprint rad), in1 = (observer pc, shift), in2 = (near radius pc,
        // bins per face side, buffer address low, high), in3 = (the displacement of the observer from
        // where the stars were built (pc), drift bound rad). No dust, no glow. o0 = (rgb, 0).
        float4 nearStars = float4((float) in2.x, (float) in2.y, asfloat((uint) in2.z), asfloat((uint) in2.w));
        float3 c = StarfieldSky((float3) in1.xyz, normalize((float3) in0.xyz), (float) in0.w,
                                float4(1.0, 1.0, 1.0, 1.0), float4(0.0, 0.0, 6.0, 0.0), nearStars,
                                (float4) in3, (float) in1.w);
        o0 = double4((double3) c, 0.0);
    }
    else if (pushConsts.test == TEST_STARKERNEL)
    {
        // in0 = (jx, screen sigma px), in1 = (jy, star angular radius rad), in2 = (star image
        // offset u, v in px from the centre pixel). The lens map is the linear one D = J uv.
        // o0 = (sum of the point weights over the 5 x 5 pixels around it, |det J|, J ok,
        //       centre pixel's weight), o1.x = sum over the 9 x 9 pixels of SfAddStar with
        //       B = 1 (point and disc).
        float3 jx = (float3) in0.xyz;
        float3 jy = (float3) in1.xyz;
        float  angR = (float) in1.w;
        float2 uv = (float2) in2.xy;
        float  ok;
        SfKernel K = SfKernelPixel(jx, jy, (float) in0.w, ok);
        float sum = 0.0, centre = 0.0;
        [loop] for (int j = -2; j <= 2; ++j)
            [loop] for (int i = -2; i <= 2; ++i)
            {
                float w = SfStarWeight(K, jx * (uv.x - float(i)) + jy * (uv.y - float(j)), angR);
                sum += w;
                if (i == 0 && j == 0) centre = w;
            }
        float tot = 0.0;
        [loop] for (int j2 = -4; j2 <= 4; ++j2)
            [loop] for (int i2 = -4; i2 <= 4; ++i2)
            {
                float3 D  = jx * (uv.x - float(i2)) + jy * (uv.y - float(j2));
                float3 s3 = float3(0.0, 0.0, 0.0);
                SfAddStar(K, s3, D, length(D), angR, float3(1.0, 1.0, 1.0));
                tot += s3.x;
            }
        o0 = double4((double) sum, (double) (1.0 / K.invDet), (double) ok, (double) centre);
        o1 = double4((double) tot, 0.0, 0.0, 0.0);
    }
    else if (pushConsts.test == TEST_STARBANDS)
    {
        // in0.x = band. o0 = (mean flux of a star at 1 pc, rgb; A of the brightest member),
        // o1 = the tables (kSfJ, kSfA). The members as Starfield.hlsli draws them.
        int    k  = (int) in0.x;
        float  Lk = kSfL[k], T0 = kSfT[k];
        float  gf = ceil(256.0 * kSfGiant[k]) / 256.0;
        float3 ms = float3(0.0, 0.0, 0.0), gi = float3(0.0, 0.0, 0.0);
        [loop] for (int j = 0; j < 256; ++j)
        {
            float L  = Lk * exp2(2.0 * float(j) / 255.0 - 1.0);
            float Tm = T0 * pow(L / Lk, 0.12);
            float Rm = SfRadiusPc(L, Tm);
            ms += SfDiscRadiance(Tm) * (0.8 * 3.14159265 * Rm * Rm / 256.0);
            if (gf > 0.0)
            {
                float Rg = SfRadiusPc(L, kSfGiantT[k]);
                gi += SfDiscRadiance(kSfGiantT[k]) * (0.8 * 3.14159265 * Rg * Rg / 256.0);
            }
        }
        float3 J  = (1.0 - gf) * ms + gf * gi;
        float  Tb = T0 * exp2(0.12);
        float3 Bm = SfDiscRadiance(Tb);
        float  Rb = SfRadiusPc(2.0 * Lk, Tb);
        float  a  = max(Bm.x, max(Bm.y, Bm.z)) * Rb * Rb;
        if (gf > 0.0)
        {
            float3 Bg = SfDiscRadiance(kSfGiantT[k]);
            float  Rg = SfRadiusPc(2.0 * Lk, kSfGiantT[k]);
            a = max(a, max(Bg.x, max(Bg.y, Bg.z)) * Rg * Rg);
        }
        o0 = double4((double3) J, (double) sqrt(0.4 * a));
        o1 = double4((double3) kSfJ[k], (double) kSfA[k]);
    }
    else if (pushConsts.test == TEST_STARPATCH)
    {
        // in0 = (centre direction, footprint rad), in1 = (observer pc, seed),
        // in2 = (vis, reach cells, glow gain, dust gain), in3.xy = grid spacing (rad), optional shift.
        // o0 = (sum of the radiance over a 16 x 16 grid around the centre, rgb; sum of luma^2).
        float3 d0 = normalize((float3) in0.xyz);
        float3 e1 = normalize(cross(d0, abs(d0.z) < 0.9 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0)));
        float3 e2 = cross(d0, e1);
        float  h  = (float) in3.x;
        float4 p0 = float4(1.0, 1.0, (float) in1.w, 1.0);
        float4 p1 = float4((float) in2.w, (float) in2.z, (float) in2.y, (float) in2.x);
        float3 s  = float3(0.0, 0.0, 0.0);
        float  s2 = 0.0;
        [loop] for (int j = 0; j < 256; ++j)
        {
            float3 dir = normalize(d0 + h * ((float(j % 16) - 7.5) * e1 + (float(j / 16) - 7.5) * e2));
            float3 c   = StarfieldSky((float3) in1.xyz, dir, (float) in0.w, p0, p1, float4(0, 0, 0, 0),
                                      float4(0, 0, 0, 0), in3.y > 0.0 ? (float) in3.y : 1.0);
            float  l   = dot(c, float3(0.2126, 0.7152, 0.0722));
            s  += c;
            s2 += l * l;
        }
        o0 = double4((double3) s, (double) s2);
    }
    else if (pushConsts.test == TEST_LATTICEW)
    {
        // in0 = (accept a, relative step r). Over the 65536 values u = i / 65536 the shader's
        // hash takes: o0 = (mean weight at a, the largest change of one cell's weight from a to
        // a (1 + r), the mean of the old hard test u < a, 0).
        float a  = (float) in0.x;
        float a1 = a * (1.0 + (float) in0.y);
        float m = 0.0, hard = 0.0, jump = 0.0;
        [loop] for (uint i0 = 0u; i0 < 256u; ++i0)      // summed in two levels: fp32 round-off
        {
            float mi = 0.0;
            [loop] for (uint i1 = 0u; i1 < 256u; ++i1)
            {
                float u  = float(i0 * 256u + i1) / 65536.0;
                float w0 = SfLatticeWeight(u, a);
                mi   += w0;
                hard += u < a ? 1.0 : 0.0;
                jump  = max(jump, abs(SfLatticeWeight(u, a1) - w0));
            }
            m += mi;
        }
        o0 = double4((double) (m / 65536.0), (double) jump, (double) (hard / 65536.0), 0.0);
    }
    else if (pushConsts.test == TEST_PILOTJAC)
    {
        // in0 = (offsets 0 and 1 in px), in1 = (offsets 2 and 3), in2 = (jx, curvature c),
        // in3 = (jy, nf). The pilots' direction differences are d_k = jx o_k.x + jy o_k.y
        // + c |o_k|^2 e, e a fixed unit vector (a map that is not exactly linear).
        // o0 = jx fitted, o1 = jy fitted, o2 = (res2, fit kept, linear, normal determinant).
        float2 fo[4] = {float2((float) in0.x, (float) in0.y), float2((float) in0.z, (float) in0.w),
                        float2((float) in1.x, (float) in1.y), float2((float) in1.z, (float) in1.w)};
        float3 tjx = (float3) in2.xyz, tjy = (float3) in3.xyz;
        float  cur = (float) in2.w;
        uint   nf  = (uint) in3.w;
        float3 e   = float3(0.36, 0.48, 0.8);
        float3 fd[4];
        [unroll] for (uint k = 0u; k < 4u; ++k)
            fd[k] = tjx * fo[k].x + tjy * fo[k].y + cur * dot(fo[k], fo[k]) * e;
        float3 jx, jy;
        float  res2;
        bool   fit = PilotJacobianFit(fo, fd, nf, jx, jy, res2);
        o0 = double4((double3) jx, 0.0);
        o1 = double4((double3) jy, 0.0);
        o2 = double4((double) res2, fit ? 1.0 : 0.0, (fit && PilotFitIsLinear(jx, jy, res2, nf)) ? 1.0 : 0.0,
                     (double) PilotNormalDet(PilotNormal(fo, nf)));
    }
    else if (pushConsts.test == TEST_SKYABERR)
    {
        // in0 = (n' xyz, gamma), in1 = (beta-hat xyz, blend). o0 = (rest-frame direction, g)
        float g;
        float3 n = SkyAberrate((float3) in0.xyz, (float3) in1.xyz, (float) in0.w, (float) in1.w, g);
        o0 = double4((double3) n, (double) g);
    }

    uint b = i * OUT_STRIDE;
    g_Out[b + 0] = (float64_t4) o0;
    g_Out[b + 1] = (float64_t4) o1;
    g_Out[b + 2] = (float64_t4) o2;
    g_Out[b + 3] = (float64_t4) o3;
    g_Out[b + 4] = (float64_t4) o4;
    g_Out[b + 5] = (float64_t4) o5;
    g_Out[b + 6] = (float64_t4) o6;
    g_Out[b + 7] = (float64_t4) o7;
}
