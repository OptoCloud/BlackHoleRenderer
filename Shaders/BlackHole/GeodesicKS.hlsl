// BlackHole/GeodesicKS.hlsl - null-geodesic integration in Kerr-Schild (FP64).
//
// GPU port of Source/Physics/Geodesic.{h,cpp}. First-order Hamiltonian system in
// covariant momentum p_mu:
//   dx^mu/dl =  g^{mu nu} p_nu          (closed form, no matrix)
//   dp_mu/dl = -1/2 (d_mu g^{ab}) p_a p_b
// Integrated with RK4 and a near-horizon step ceiling; adaptive Dormand-Prince exists only
// in the CPU reference (Source/Physics/Geodesic.cpp).

#ifndef BLACKHOLE_GEODESIC_KS_HLSL
#define BLACKHOLE_GEODESIC_KS_HLSL

// Relative Hamiltonian drift a step may introduce before it is rejected and
// halved. Single precision cannot resolve 1e-8 (H is a sum of O(1) terms, so its
// own rounding noise is ~1e-6): with the double tolerance every float step would
// be rejected nine times and the ray abandoned.
// (The GPU tests define KS_H_TOL themselves to force the reject-exhaustion path, and
// KS_STEP_SCALE to scale every step cap for the convergence test: Shaders/Tests/ShaderTests.hlsl.)
#ifndef KS_H_TOL
#ifdef KS_FP32
#define KS_H_TOL 3e-5
#else
#define KS_H_TOL 1e-8
#endif
#endif

// Factor on every step cap. 1 in the renderer; the GPU tests scale it to check that the
// result converges at RK4's order as the steps shrink.
#ifndef KS_STEP_SCALE
#define KS_STEP_SCALE 1.0
#endif

// Bisections that locate the thin-disk crossing on the step's Hermite curve: the crossing is
// resolved to 2^-11 of a step. (The tests raise it to see the integrator's own order.)
#ifndef KS_CROSS_BISECTIONS
#define KS_CROSS_BISECTIONS 10
#endif

// Called once per RK4 attempt (accepted or rejected). Empty in the renderer; the GPU tests count
// the attempts with it (each costs three RHS evaluations and a Hamiltonian).
#ifndef KS_ON_ATTEMPT
#define KS_ON_ATTEMPT()
#endif

#include "KerrSchildKS.hlsl"
#include "CaptureKS.hlsl"
#include "DiskPattern.hlsl"
#include "SceneObject.hlsl"

#include "Codes.hlsli"
#include "WeakFieldKerr.hlsli"   // WfSpinFirst: the frame dragging tail beyond the escape sphere

// H = 1/2 g^{mu nu} p_mu p_nu = 1/2 ( eta(p,p) - f (l.p)^2 ).
double HamiltonianKS(double3 pos, double4 p, double M, double a)
{
    KSPoint k = EvalKS(pos, M, a);
    double lp = SumDot(k.l_up, p);
    return 0.5 * (EtaDot(p, p) - k.f * lp * lp);
}

// RHS: dX = g^{mu nu} p_nu ; dP = -1/2 d_mu g^{ab} p_a p_b.
void RhsKS(double3 pos, double4 P, double M, double a,
           out double4 dX, out double4 dP)
{
    KSPoint k = EvalKS(pos, M, a);
    KSDeriv d = EvalKSDeriv(pos, M, a, k);

    double lp = SumDot(k.l_up, P);

    // dX^mu = eta^{mu nu} P_nu - f l^mu (l.P).  eta-raise flips the time sign.
    dX[0] = -P[0] - k.f * k.l_up[0] * lp;
    dX[1] =  P[1] - k.f * k.l_up[1] * lp;
    dX[2] =  P[2] - k.f * k.l_up[2] * lp;
    dX[3] =  P[3] - k.f * k.l_up[3] * lp;

    // dP_t = 0 (stationary). dP_i = 1/2 (d_i f) lp^2 + f lp (d_i l . P).
    dP[0] = 0.0;
    [unroll] for (int i = 1; i <= 3; ++i)
    {
        double dlp = SumDot(d.dl_up[i], P);
        dP[i] = 0.5 * d.df[i] * lp * lp + k.f * lp * dlp;
    }
}

// One RK4 step given the first stage (k1 = RhsKS at the start point). The integrator loop
// already evaluates that for its step-size rule, and a rejected step is retried from the
// same point with a smaller h, so k1 is computed once per step instead of once per attempt.
void RK4StepK1KS(inout double4 X, inout double4 P, double M, double a, double h, double4 k1x, double4 k1p)
{
    double4 k2x, k2p, k3x, k3p, k4x, k4p;
    RhsKS((X + 0.5 * h * k1x).yzw, P + 0.5 * h * k1p, M, a, k2x, k2p);
    RhsKS((X + 0.5 * h * k2x).yzw, P + 0.5 * h * k2p, M, a, k3x, k3p);
    RhsKS((X +       h * k3x).yzw, P +       h * k3p, M, a, k4x, k4p);

    X += (h / 6.0) * (k1x + 2.0 * k2x + 2.0 * k3x + k4x);
    P += (h / 6.0) * (k1p + 2.0 * k2p + 2.0 * k3p + k4p);
}

void RK4StepKS(inout double4 X, inout double4 P, double M, double a, double h)
{
    double4 k1x, k1p;
    RhsKS(X.yzw, P, M, a, k1x, k1p);
    RK4StepK1KS(X, P, M, a, h, k1x, k1p);
}

double3 HermitePositionKS(double3 x0, double3 x1, double3 v0, double3 v1, double h, double t)
{
    double t2=t*t, t3=t2*t;
    return (2.0*t3-3.0*t2+1.0)*x0 + (t3-2.0*t2+t)*h*v0
         + (-2.0*t3+3.0*t2)*x1 + (t3-t2)*h*v1;
}

// Everything a ray can hit or be lit by, in one value. The integrator used to take these
// as thirteen separate arguments, eight of them float4 in a row: swapping two compiled
// silently. Built from the black-hole uniform by MakeKSScene (TransportCommon.hlsl); the
// GPU tests pass a zeroed one (nothing but the hole).
struct KSScene
{
    bool   diskOn;
    double diskDir;      // orbit direction: +1 counterclockwise about +Z, -1 clockwise (0 reads as +1)
    double diskInner;
    double diskOuter;
    float4 diskLook;
    float4 diskLook2;
    float4 diskLook3;
    float4 starPosRadius;
    float  starMinRadius;   // smallest radius the star is tested with (about a pixel at its distance)
    float4 objPosSize;
    float4 objParams;
    float4 sunDirSize;
    float4 sunColor;
    int    diskDebug;
};

// Needs HermitePositionKS and KSScene above.
#include "DiskVolume.hlsl"

struct KSResult
{
    int    outcome;
    float3 escapeDir;   // valid when outcome == KS_ESCAPED
    int    steps;
    double closestR;
    double diskR;       // valid when outcome == KS_DISK (equatorial crossing radius)
    float  diskDensity; // valid when outcome == KS_DISK (DiskPattern gas density, 0..1)
    float  starMu;      // valid when outcome == KS_STAR: cos(angle between ray and surface normal)
    double3 starHit;    // valid when outcome == KS_STAR: hit point relative to the hole
    float  starScale;   // valid when outcome == KS_STAR: (true radius / tested radius)^2, <= 1
    float3 objHit;      // valid when outcome == KS_OBJECT: hit point relative to the HOLE
    float3 objNormal;   // valid when outcome == KS_OBJECT: world-space surface normal
    float3 objView;     // valid when outcome == KS_OBJECT: ray direction at the hit
    float  objSunVis;   // valid when outcome == KS_OBJECT: 0..1 sunlight reaching the hit
    float  objDiskVis;  // valid when outcome == KS_OBJECT: 0..1 disk light reaching the hit
    float  sweep;       // total angle (rad) the ray swept around the hole: < ~pi for a direct
                        // ray, + ~pi per extra half orbit -> which photon-ring order it is near
    float3 volColor;    // volumetric disk: radiance gathered in front of whatever the ray ended on
    float  volT;        // volumetric disk: transmittance to it (1 = no gas in between)
};

// Integrate a backward camera ray (covariant momentum P0) from startPos until
// it is captured by the horizon, escapes the influence sphere, hits the
// (opaque equatorial) disk, or exhausts the step budget.

KSResult IntegrateKS(double3 startPos, double4 P0, double M, double a,
                     double rHorizon, double rEscape, double hInit, int maxSteps, KSScene scene)
{
    // The names the body below has always used.
    bool   diskOn        = scene.diskOn;
    double diskInner     = scene.diskInner;
    double diskOuter     = scene.diskOuter;
    float4 diskLook      = scene.diskLook;
    float4 diskLook2     = scene.diskLook2;
    float4 diskLook3     = scene.diskLook3;
    float4 starPosRadius = scene.starPosRadius;
    float  starMinRadius = scene.starMinRadius;
    float4 objPosSize    = scene.objPosSize;
    float4 objParams     = scene.objParams;
    float4 sunDirSize    = scene.sunDirSize;
    float4 sunColor      = scene.sunColor;
    int    diskDebug     = scene.diskDebug;

    KSResult res;
    res.outcome   = KS_MAXED;
    res.escapeDir = float3(0.0, 0.0, 1.0);
    res.steps     = 0;
    res.closestR  = rEscape;
    res.diskR     = 0.0;
    res.diskDensity = 0.0;
    res.starMu = 1.0;
    res.starHit = double3(0.0, 0.0, 0.0);
    res.starScale = 1.0;
    res.objHit = float3(0, 0, 0);
    res.objNormal = float3(0, 0, 1);
    res.objView = float3(0, 0, 1);
    res.objSunVis = 1.0;
    res.objDiskVis = 1.0;
    res.sweep = 0.0;
    res.volColor = float3(0, 0, 0);
    res.volT = 1.0;
    // Volumetric disk (DiskVolume.hlsl) instead of the thin sheet when diskLook2.w = H/r > 0.
    bool volOn = diskOn && DiskVolumeOn(diskLook2);

    double4 X = double4(0.0, startPos.x, startPos.y, startPos.z);
    // Integrate the ray at unit energy at infinity (|p_t| = 1). A null geodesic does not
    // care about its momentum's scale, but the step control below does: the affine step
    // caps (hInit, 0.1 r) and the Hamiltonian tolerance (KS_H_TOL * max(|P|^2, 1)) are tuned
    // for |P| ~ 1. A camera moving at 0.999c hands over momenta near 0.02 (looking ahead) and
    // 45 (looking back): ahead, the rays crawled and ran out of steps or were accepted with a
    // tolerance 2000x too loose, which broke the fast view as soon as rays were integrated
    // instead of taking the weak-field shortcut, i.e. close to the hole. Only the gas reads
    // the momentum's absolute scale (its redshift); it gets the original scale back below.
    // A static camera has p_t = 1 exactly, so this changes nothing for it.
    double  pScale = max(abs(P0[0]), 1e-3 * SqrtKS(dot(P0, P0)));
    double4 P = P0 / pScale;
    bool capturePlunge = false;
    double nextCaptureR = 3.0 * M;

    double absorbR  = rHorizon * 1.001;   // eps_h = 1e-3

    // Radius that holds everything a ray can hit or be strongly bent by. Inside it (plus a
    // margin) a step travels at most 3 M, so nothing is stepped over. Outside it the cap
    // grows with the distance to that region: space is nearly flat there, and a fixed 3 M
    // cap made a camera at d need d / 3M steps just to arrive (from a few thousand M every
    // ray ran out of steps and the whole picture went black).
    double rFar = 12.0 * M;
    if (diskOn)               rFar = max(rFar, diskOuter);
    if (starPosRadius.w > 0.0) rFar = max(rFar, (double) (length(starPosRadius.xyz) + max(starPosRadius.w, starMinRadius)));
    if (objPosSize.w > 0.0)    rFar = max(rFar, (double) (length(objPosSize.xyz) + 4.0 * objPosSize.w));
    double rEsc2    = rEscape * rEscape;

    // State before the latest step, for the exact escape-sphere crossing below.
    double4 Xprev = X;
    double4 Pprev = P;

    // Carried from one step to the next, so neither is evaluated twice at the same point:
    // H at the current point (the accepted step's drift test computed it), and the RHS at
    // the current point when the gas or the thin-sheet crossing needed it at the step's end.
    double  curH = HamiltonianKS(X.yzw, P, M, a);
    double4 endV = double4(0, 0, 0, 0), endForce = double4(0, 0, 0, 0);
    bool    endValid = false;

    // The ordinary budget is a hard bound; guaranteed plunges terminate above
    // the horizon once their remaining emission/geometry corridor is empty.
    [loop]
    for (int i = 0; i < maxSteps; ++i)
    {
        double r = KerrRadiusKS(X.yzw, a);
        res.closestR = min(res.closestR, r);
        // Test at launch, then only after the remaining radial interval has
        // shrunk. Skipping a check only delays the shortcut, never forces it.
        if (i == 0 || (!capturePlunge && r < nextCaptureR && (!diskOn || r < diskInner)))
        {
            capturePlunge = GuaranteedCaptureKS(X.yzw, P, M, a, rHorizon);
            nextCaptureR = min(3.0 * M, 0.95 * r);
        }
        // Guaranteed plunge is not yet guaranteed black: preserve any possible
        // disk/body hit ahead. Once the remaining corridor is empty, stop without
        // attempting to cross a past horizon in ingoing KS coordinates.
        double rhoBound=SqrtKS(r*r+a*a);
        bool starClear=starPosRadius.w<=0.0 ||
            length(starPosRadius.xyz)-max(starPosRadius.w,starMinRadius)>rhoBound;
        bool objectClear=objPosSize.w<=0.0 || length(objPosSize.xyz)-4.0*objPosSize.w>rhoBound;
        if (capturePlunge && (!diskOn || r<diskInner) && starClear && objectClear)
        {
            res.outcome=KS_ABSORBED;
            res.steps=i;
            return res;
        }

        if (r <= absorbR)
        {
            res.outcome = KS_ABSORBED;
            res.steps   = i;
            return res;
        }

        double rho2 = X[1] * X[1] + X[2] * X[2] + X[3] * X[3];
        if (rho2 > rEsc2)
        {
            // Escape direction = contravariant spatial velocity k^i = dX^i, taken AT THE
            // ESCAPE SPHERE, not at wherever the step that crossed it happened to land
            // Space is still slightly curved out here, so the landing point
            // - which moves by up to a whole step when the step COUNT changes by one -
            // shifted the exit direction by a fraction of a pixel along contours of
            // constant step count. That is a real sub-pixel banding of the lensed sky,
            // and anything that differentiates exit directions (the sky-footprint
            // estimate in TileTransport) turned it into faint lines across the frame.
            double4 dX, dP;
            RhsKS(X.yzw, P, M, a, dX, dP);
            double3 v1 = double3(dX[1], dX[2], dX[3]);
            v1 /= max(LengthKS(v1), 1e-30);

            double4 dX0, dP0;
            RhsKS(Xprev.yzw, Pprev, M, a, dX0, dP0);
            double3 v0 = double3(dX0[1], dX0[2], dX0[3]);
            v0 /= max(LengthKS(v0), 1e-30);

            // Fraction of the last step at which rho crossed rEscape (rho is ~linear
            // in the step out here). i == 0 means the ray started outside: f = 1.
            double rho0 = LengthKS(Xprev.yzw);
            double rho1 = SqrtKS(rho2);
            double f = (rho1 - rho0 > 1e-12) ? saturate((rEscape - rho0) / (rho1 - rho0)) : 1.0;
            double3 v = v0 + f * (v1 - v0);
            double  len = LengthKS(v);
            if (len < 1e-30) len = 1e-30;
            v /= len;
            // The ray keeps bending beyond the escape sphere. To first order in M/R the
            // spatial track there is the Schwarzschild one, y = b - (M/b)(2x^2 + y^2)/r, whose
            // tangent still turns toward the hole by
            //     delta = (M/R) (2 tan(psi/2) - sin(psi) cos(psi))
            // between radius R and infinity, psi = angle between the outward radius and the
            // ray. Without it the sky direction was off by up to 2M/R (2.3 degrees at
            // R = 50 M for a ray leaving sideways, ~0.8 degrees typically) and changed with
            // the camera distance, because the escape radius follows the camera.
            {
                double3 xc  = Xprev.yzw + f * (X.yzw - Xprev.yzw);
                double  R   = max(LengthKS(xc), 1e-30);
                double3 xh  = xc / R;
                double  c   = clamp(dot(v, xh), -1.0, 1.0);
                double  sn  = SqrtKS(max(1.0 - c * c, 0.0));
                if (sn > 1e-9 && c > -0.999)
                {
                    double3 n     = (c * v - xh) / sn;                  // unit, across the ray, toward the hole
                    double  delta = (M / R) * (2.0 * (1.0 - c) / sn - sn * c);
                    v = v * (1.0 - 0.5 * delta * delta) + n * delta;   // small angle
                    v /= LengthKS(v);
                }
                // The spin part of the same tail, first order in M a / R^2: the frame dragging
                // deflection from R to infinity (WeakFieldKerr.hlsli, validated against the CPU
                // reference in Tests/TestWeakFieldKerr.cpp). Float is ample for a term of 1e-4.
                if (a != 0.0)
                {
                    float3 xf = float3(xc);
                    float3 vf = float3(v);
                    WfGeom g  = WfMakeGeom(xf, vf);
                    v += double3(WfSpinFirst(float(M), float(a), xf, vf, g));
                    v /= LengthKS(v);
                }
            }
            res.escapeDir = float3(v);
            res.outcome   = KS_ESCAPED;
            res.steps     = i;
            return res;
        }

        // Affine step bounded by momentum change and spatial travel. Ingoing
        // KS coordinates give large past-ray velocities near the horizon, so
        // a radius-only ceiling is insufficient: divide by the actual speed.
        double4 v, force;
        if (endValid) { v = endV; force = endForce; }
        else          RhsKS(X.yzw, P, M, a, v, force);
        endValid = false;
        double speed = max(LengthKS(v.yzw), 1e-30);
        double pnorm = SqrtKS(dot(P, P));
        double fnorm = SqrtKS(dot(force, force));
        double h = hInit;
        double travelCap = max(3.0 * M, 0.1 * (r - rFar - 3.0 * M));
        if (r > 10.0 * M)   h = min(0.1 * r, travelCap);
        h = min(h, 0.04 * pnorm / max(fnorm, 1e-30));
        h = min(h, travelCap / speed);
        double rdot = dot(SigmaGradRKS(X.yzw, r, a), v.yzw) / KerrSigmaKS(X.yzw, r, a);
        h = min(h, 0.15 * max(r - rHorizon, 1e-6 * M) / max(abs(rdot),1e-30));
        // Keep one full spatial step (3 M) plus the Kerr radius offset
        // (rho - r <= |a| <= M) around the rim. Farther out the travel
        // cap grows more slowly than the distance to the disk.
        if (diskOn && !volOn && abs(X[3]) < M && r <= diskOuter + 4.0 * M)
            h = min(h, 0.15 * M / speed);
        if (volOn) h = min(h, VolumeStepCap(X.yzw, r, speed, v[3], diskInner, diskOuter, diskLook2.w));
        h *= KS_STEP_SCALE;
        h = max(h, 1e-8 * M);

        double zPrev = X[3];
        double3 posPrev = X.yzw;
        Xprev = X;
        Pprev = P;
        // Reject inaccurate steps, rather than silently accepting a null-guard
        // failure. Compare Hamiltonian DRIFT, not its accumulated residual.
        double oldH = curH;
        double4 nextX, nextP;
        bool nonFinite = false;
        [loop] for (int retry = 0; retry < 9; ++retry)
        {
            // Halve before a retry, not after a rejection: when all nine are rejected, h stays
            // the step actually taken (the gas and the thin-sheet crossing below use it).
            if (retry > 0) h *= 0.5;
            nextX = X; nextP = P;
            KS_ON_ATTEMPT();
            RK4StepK1KS(nextX, nextP, M, a, h, v, force);   // v, force = RhsKS(X, P) from above
            double newH  = HamiltonianKS(nextX.yzw, nextP, M, a);
            // A NaN or infinite state is no step-size problem: no smaller step cures it, and the
            // drift test would reject all nine attempts of every step until maxSteps.
            float hf = (float) newH;
            if (isnan(hf) || isinf(hf)) { nonFinite = true; break; }
            double drift = abs(newH - oldH);
            double tolerance = KS_H_TOL * max(dot(P, P), 1.0);
            curH = newH;                // the last attempt (the smallest step) stands if none is accepted
            if (drift <= tolerance) break;
        }
        if (nonFinite)
        {
            res.steps = i + 1;          // outcome stays KS_MAXED (a black pixel), after one step
            return res;
        }
        // All retries rejected: the drift is round-off the step size cannot cure, not a failing
        // step. Keep the smallest-step result instead of killing the ray (which showed as a
        // blinking black pixel); the next step's drift is measured from it.
        X = nextX; P = nextP;
        res.steps = i + 1;

        // Angle swept around the hole on this step (atan2 of |cross|, dot: exact for the
        // tiny per-step angles where acos loses precision; the positions are never 0).
        double3 angularCross = double3(posPrev.y * X[3] - posPrev.z * X[2],
                                      posPrev.z * X[1] - posPrev.x * X[3],
                                      posPrev.x * X[2] - posPrev.y * X[1]);
        res.sweep += atan2((float) LengthKS(angularCross), (float) dot(posPrev, X.yzw));

        // Companion star: a sphere at a real position, tested against the straight
        // chord of this step. Far from the hole (where a star can survive at all) the
        // path is nearly straight over one step, so the chord is an excellent stand-in,
        // and it keeps large steps from jumping over a body smaller than the step.
        double tStar = 2.0;                                   // > 1 = no hit on this step
        if (starPosRadius.w > 0.0)
        {
            double3 sc  = double3(starPosRadius.xyz);
            // A star smaller than a pixel would be missed by most rays and flicker in
            // and out (a Sun-like star near a supermassive hole is ~0.1 M across: a few
            // pixels at best). Test against a sphere at least ~1.5 px wide instead and
            // dim it by the area ratio, so the star always registers and its total light
            // is what the true disc would have delivered.
            double  srTrue = (double) starPosRadius.w;
            double  sr  = max(srTrue, (double) starMinRadius);
            res.starScale = (float) ((srTrue * srTrue) / (sr * sr));
            double3 seg = X.yzw - posPrev;
            double3 oc  = posPrev - sc;
            double  qa  = dot(seg, seg);
            double  qb  = dot(oc, seg);
            double  qc  = dot(oc, oc) - sr * sr;
            double  disc = qb * qb - qa * qc;
            if (disc > 0.0 && qa > 1e-20)
            {
                double t0 = (-qb - SqrtKS(disc)) / qa;
                if (t0 >= 0.0 && t0 <= 1.0)
                {
                    tStar = t0;
                    double3 hit = posPrev + t0 * seg;
                    double3 n   = (hit - sc) / sr;
                    double3 dir = seg / SqrtKS(qa);
                    res.starMu  = (float) abs(dot(n, dir));
                    res.starHit = hit;
                }
            }
        }

        // Solid scene object: sphere-trace its SDF along this step's chord.
        double tObj = 2.0;
        if (objPosSize.w > 0.0)
        {
            float3 c0 = float3(posPrev) - objPosSize.xyz;
            float3 c1 = float3(X.yzw)   - objPosSize.xyz;
            ObjHit oh = ObjTraceChordAny(c0, c1, objPosSize.w, objParams);
            float  to = oh.t;
            if (to <= 1.0)
            {
                tObj = (double) to;
                float3 hp = lerp(c0, c1, to);
                float4 nprm = objParams;
                if (nprm.x > 3.5) nprm.x = 0.0;                   // preview: mesh shown as a sphere
                res.objNormal = (oh.hasNormal > 0.5) ? oh.normal : ObjNormal(hp, objPosSize.w, nprm);
                res.objHit    = hp + objPosSize.xyz;
                res.objView   = normalize(c1 - c0);

                // Shadow rays (see ObjLightVisibility). The shading normal faces the viewer.
                float3 nl = res.objNormal;
                if (dot(nl, res.objView) > 0.0) nl = -nl;
                if (sunDirSize.w > 0.0 && dot(nl, sunDirSize.xyz) > 0.0)
                    res.objSunVis = ObjLightVisibility(hp, nl, sunDirSize.xyz, objPosSize.xyz, objPosSize.w, objParams,
                                                       (float) M, diskOn != 0, (float) diskInner, (float) diskOuter,
                                                       diskLook, diskLook2, 1e6);
                float3 toHole = -res.objHit;
                float  dHole  = max(length(toHole), 1e-3);
                toHole /= dHole;
                if (dot(nl, toHole) > 0.0)
                {
                    // Light from the inner disk: stop the shadow segment short of the hole so
                    // the hole's own capture test does not black out its own light source.
                    ObjHit sd = ObjTraceChordAny(hp + nl * (4e-3 * objPosSize.w),
                                                 hp + nl * (4e-3 * objPosSize.w) + toHole * min(4.0 * objPosSize.w, dHole),
                                                 objPosSize.w, objParams);
                    res.objDiskVis = (sd.t <= 1.0) ? 0.0 : 1.0;
                }
            }
        }
        // Whichever of the two bodies is nearer along the chord wins.
        if (tObj < tStar) tStar = 3.0 + tObj;      // 3..4 = "object at t - 3" (keeps one ordering variable)

        // Volumetric disk: gather the gas along this step, up to a solid body if one cut it.
        if (volOn)
        {
            double tCut = (tStar >= 3.0) ? tStar - 3.0 : min(tStar, 1.0);
            RhsKS(X.yzw, P, M, a, endV, endForce);
            endValid = true;
            // In the camera's own momentum scale (above): velocities and momenta x pScale, the
            // affine step / pScale. Positions along the step are unchanged.
            DiskVolumeStep(posPrev, X.yzw, v.yzw * pScale, endV.yzw * pScale, Pprev * pScale, P * pScale,
                           h / pScale, tCut, M, a, scene, res.volColor, res.volT);
            if (res.volT < VOL_T_MIN) { res.outcome = KS_VOLUME; return res; }
        }

        // Equatorial-plane crossing (z sign change) -> opaque disk hit (thin-sheet mode).
        if (diskOn && !volOn && ((zPrev < 0.0 && X[3] >= 0.0) || (zPrev > 0.0 && X[3] <= 0.0)))
        {
            // Refine the event on the integrated curve rather than its chord.
            double lo = 0.0, hi = 1.0;
            RhsKS(X.yzw,P,M,a,endV,endForce);
            endValid = true;
            [loop] for (int root = 0; root < KS_CROSS_BISECTIONS; ++root)
            {
                double mid = 0.5 * (lo + hi);
                double3 test = HermitePositionKS(posPrev,X.yzw,v.yzw,endV.yzw,h,mid);
                if ((test.z < 0.0) == (zPrev < 0.0)) lo = mid;
                else hi = mid;
            }
            double f = 0.5 * (lo + hi);
            if (tStar >= 3.0) { if (tStar - 3.0 < f) { res.outcome = KS_OBJECT; return res; } }
            else if (tStar < f) { res.outcome = KS_STAR; return res; }   // the star is in front of the plane crossing
            double3 crossPos = HermitePositionKS(posPrev,X.yzw,v.yzw,endV.yzw,h,f);
            double rc = KerrRadiusKS(crossPos, a);
            if (rc >= diskInner && rc <= diskOuter)
            {
                // The disk is patchy gas, not a plate: stop here with probability =
                // local opacity, otherwise fly on through (and maybe hit the far side,
                // or the lensed underside, or the sky). Sub-sampling resolves it.
                float dens = DiskDensity((float) crossPos.x, (float) crossPos.y, (float) rc,
                                         (float) diskInner, (float) diskOuter, diskLook, diskLook2);
                if (DiskCoin((float) crossPos.x, (float) crossPos.y) < DiskOpacity(dens, (float) rc, (float) diskOuter, diskLook.w))
                {
                    res.outcome     = KS_DISK;
                    res.diskR       = rc;
                    res.diskDensity = dens;
                    return res;
                }
            }
        }
        if (tStar >= 3.0) { res.outcome = KS_OBJECT; return res; }
        if (tStar <= 1.0) { res.outcome = KS_STAR; return res; }
    }
    return res;
}

#endif // BLACKHOLE_GEODESIC_KS_HLSL
