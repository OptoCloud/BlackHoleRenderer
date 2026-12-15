// FlatSpace/SkyAberration.hlsli - what a fast camera sees of a sky at rest (special
// relativity, flat space: the far tier's sky-only pass, where the hole is too far to matter).
//
// The camera moves with 4-velocity u = (gamma, gamma beta betaHat). A pixel looks along n'
// (a unit vector, the apparent direction of the source). The source's direction in the rest
// frame (where the stars are at rest), and the frequency ratio g = nu_obs / nu_emit:
//     n = [ n' + ((gamma - 1) (n'.bh) - gamma beta) bh ] / (gamma (1 - beta n'.bh))
//     g = 1 / (gamma (1 - beta n'.bh))
// (cos theta = (cos theta' - beta) / (1 - beta cos theta'): the sky piles up ahead.)
//
// Made stable up to gamma ~ 1e12 in single precision: beta is never formed near 1. With
// rapidity eta (gamma = cosh eta), 1 - beta = 2 / (e^(2 eta) + 1) and, dividing the formula
// by gamma, everything is in terms of 1 - beta, 1 - cos theta' (from the sine) and 1 / gamma.
// `blend` (0..1) scales the rapidity: 0 = at rest, 1 = the full velocity.
//
// Pure float, no resources: included by SkyTrace.hlsl and by the GPU test harness.

#ifndef FLATSPACE_SKY_ABERRATION_HLSLI
#define FLATSPACE_SKY_ABERRATION_HLSLI

// n' = camera-frame direction, bh = unit direction of motion, gammaIn = the camera's gamma
// (u^t), blend = share of the rapidity used. Returns the rest-frame direction; g = frequency ratio.
float3 SkyAberrate(float3 np, float3 bh, float gammaIn, float blend, out float g)
{
    g = 1.0;
    float gam = max(gammaIn, 1.0);
    float eta = log(gam + sqrt(max(gam * gam - 1.0, 0.0)));
    eta *= saturate(blend);
    if (eta < 1e-7)
        return np;

    float e2     = exp(-2.0 * eta);                 // e^(-2 eta), no overflow
    float oneMB  = 2.0 * e2 / (1.0 + e2);           // 1 - beta = 2 / (e^(2 eta) + 1)
    float beta   = 1.0 - oneMB;
    float invGam = 2.0 * exp(-eta) / (1.0 + e2);    // 1 / cosh(eta)

    float c  = dot(np, bh);                         // cos theta'
    float3 perp = np - c * bh;
    float s2 = dot(perp, perp);                     // sin^2 theta'
    float oneMC = c > 0.0 ? s2 / (1.0 + c) : 1.0 - c;           // 1 - cos theta', stable ahead
    float den = oneMC + oneMB * c;                  // 1 - beta c  (exact: oneMC + (1 - beta) c)
    den = max(den, 1e-30);

    // n = [ n'/gamma + ((1 - 1/gamma) c - beta) bh ] / (1 - beta c); the bracket along bh is
    // (c - beta) - c/gamma, built from small differences: c - beta = -(1 - c) + (1 - beta).
    float along = (-oneMC + oneMB) - c * invGam;
    float3 n = (np * invGam + (along) * bh) / den;
    g = invGam / den;
    return normalize(n);
}

#endif // FLATSPACE_SKY_ABERRATION_HLSLI
