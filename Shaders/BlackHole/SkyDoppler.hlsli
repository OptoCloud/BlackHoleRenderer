// BlackHole/SkyDoppler.hlsli - frequency shift of the sky as the camera sees it.
//
// g = nu_obs / nu_emit between the camera and a static source at infinity. The camera ray is
// generated with unit local energy (TetradKS), and p_t is conserved along it, so g = 1 / p_t
// of the camera ray. It holds the camera's motion (blueshift ahead, redshift behind: the
// companion of aberration) and its depth in the potential well together.
//
// Radiance transforms as I_nu / nu^3 = invariant. For a blackbody of temperature T (diluted by
// any constant) that is exactly a blackbody at g T, so each sky colour is read as one: its
// colour temperature is fitted from the red/blue ratio (Planck, solved by Newton from the
// Wien estimate) and every channel is rescaled by the Planck ratio at its wavelength,
//     B_nu(g T) / B_nu(T) = (exp(x) - 1) / (exp(x / g) - 1),   x = h c / (lambda k T).
// A blackbody input therefore comes out as exactly the blackbody at g T. Ahead at 0.999c
// (g ~ 45) the visible band sees the source's far infrared: far brighter and blue-white.
// Behind (g ~ 1/45) it sees the Wien tail far in the ultraviolet: black.
//
// Pure float, no resources: included by SkyLookup.hlsl and by the GPU test harness.

#ifndef BLACKHOLE_SKY_DOPPLER_HLSLI
#define BLACKHOLE_SKY_DOPPLER_HLSLI

// Effective sRGB channel wavelengths (micrometres) and h c / k (micrometre kelvin).
static const float3 kSkyLambda = float3(0.610, 0.550, 0.465);
static const float  kSkyHcK    = 14388.0;
static const float  kSkyTMin   = 1000.0;
static const float  kSkyTMax   = 40000.0;
// Largest radiance the sky may carry: the clamp SkyModel.hlsli applies before the shift, below
// the rgba16f maximum (65504) of every target the sky is stored in.
static const float  kSkyRadianceMax = 60000.0;

float SkyExpm1(float y)
{
    return y < 1e-3 ? y * (1.0 + 0.5 * y) : exp(y) - 1.0;
}

// Colour temperature (K) of an RGB triple read as a blackbody, from its blue/red ratio.
float SkyColourTemperature(float3 c)
{
    float r = max(c.r, 1e-20), b = max(c.b, 1e-20);
    float cR = kSkyHcK / kSkyLambda.r, cB = kSkyHcK / kSkyLambda.b;
    float lnTarget = log(b / r) - 3.0 * log(kSkyLambda.r / kSkyLambda.b);
    // Wien estimate: lnTarget = -(cB - cR) u, u = 1 / T.
    float uMin = 1.0 / kSkyTMax, uMax = 1.0 / kSkyTMin;
    float u = clamp(-lnTarget / (cB - cR), uMin, uMax);
    [unroll] for (int it = 0; it < 4; ++it)
    {
        float xR = cR * u, xB = cB * u;
        float F  = log(SkyExpm1(xR)) - log(SkyExpm1(xB)) - lnTarget;
        float dF = cR / (1.0 - exp(-xR)) - cB / (1.0 - exp(-xB));   // < 0
        u = clamp(u - F / dF, uMin, uMax);
    }
    return 1.0 / u;
}

// Angular radius in the source sky. A measured lens Jacobian already includes g.
float SkyRadiusKS(float radius, float g)
{
    return min(radius * g, 3.0);
}

float SkyShiftKS(float g, float strength)
{
    if (strength <= 0.0) return 1.0;
    return g > 0.0 ? exp(strength * log(g)) : 0.0;
}

float3 SkyLimitKS(float3 c)
{
    float m = max(c.r, max(c.g, c.b));
    return m > kSkyRadianceMax ? c * (kSkyRadianceMax / m) : c;
}

// The colour c seen with frequency ratio g. strength in 0..1 scales log g (0 = unchanged).
float3 SkyDopplerKS(float3 c, float g, float strength)
{
    if (strength <= 0.0)
        return c;
    if (!(g > 0.0))
        return float3(0.0, 0.0, 0.0);
    g = SkyShiftKS(g, strength);
    if (abs(g - 1.0) < 1e-6)
        return c;
    float  T = SkyColourTemperature(c);
    float3 x = kSkyHcK / (kSkyLambda * T);
    float3 f;
    [unroll] for (int i = 0; i < 3; ++i)
    {
        float xe = x[i] / g;
        // Far in the Wien tail exp(xe) would overflow: the ratio is 0 there, as it should be.
        // Ahead of a fast camera the ratio has no upper bound (2.5e10 for red at 1000 K and
        // g = 45): capped, so c * f stays finite and a zero channel stays zero.
        f[i] = xe > 80.0 ? 0.0 : min(SkyExpm1(x[i]) / max(SkyExpm1(xe), 1e-30), 1e30);
    }
    // Brighter than the sky's own clamp: scaled down as a whole, so the colour is kept.
    return SkyLimitKS(c * f);
}

#endif // BLACKHOLE_SKY_DOPPLER_HLSLI
