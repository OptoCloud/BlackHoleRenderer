// FlatSpace/Starfield.hlsli - an infinite, seeded field of physical stars (opt-in
// sky mode; the procedural SkyModel.hlsli sky stays the default).
//
// Everything in it is a star at a position in space:
//   * The population is the local stellar luminosity function, in 14 bands of a factor 4
//     in luminosity: red dwarfs (0.0016 Lsun, 0.02 per pc^3) up to O stars and
//     supergiants (1e5 Lsun, 3e-8 per pc^3); about 0.1 stars per pc^3 in all, as near the
//     Sun. Each band has a temperature (main sequence, with a share of cool giants in the
//     luminous bands); radius from L = 4 pi R^2 sigma T^4.
//   * Band k lives in its own hashed 3D grid with cells sized for about half a star each,
//     so the rare bright stars sit in big cells and the common faint ones in small cells.
//     A ray walks each band's cells (3D DDA) out to `reach` cells, or less where even the
//     band's brightest star would be too faint to see: individually drawn stars, with
//     parallax, at their true distance and brightness.
//   * Beyond that reach the band's stars are summed along the ray into a smooth glow,
//     from the same density and luminosity (radiance = integral of n J dl). Nothing is
//     painted on: the Milky Way band is the glow of the stars of the disk we sit in.
//   * The density follows a galaxy (exponential thin + thick disk, a bulge), so the
//     field is infinite in extent but finite in brightness (Olbers). The hole sits where
//     the Sun does, 8.2 kpc from the centre, 20 pc above the plane, with the galactic
//     frame of the procedural sky (SkyCentre / SkyPole), so the band falls in the same place.
//   * Dust: an exponential layer (100 pc) with 3D noise, about 1 mag/kpc in V in the
//     plane, reddening everything by its real distance.
//
// Brightness is physical on the scene's scale: a star's disc has the radiance of the sun
// disc (600 at 5772 K) times its V-band Planck ratio, a point carries radiance x pi R^2.
// `gain` multiplies it (1 = physical; the app passes the night-sky exposure).
//
// How a point star lands in the image is an SfKernel: per ray, an isotropic Gaussian on the
// sky (StarfieldSky: preview, VR, sky-only pass); per pixel in the full render, the star
// integrated over the pixel through the lens map's Jacobian (StarfieldSkyK, TileTransport).
//
// Units: parsecs inside; the caller passes pc per world unit (from the hole's mass in
// solar masses). HLSL only. Needs SkyModel.hlsli (hash, noise, galactic frame).

#ifndef FLATSPACE_STARFIELD_HLSLI
#define FLATSPACE_STARFIELD_HLSLI

#include "SkyModel.hlsli"

#define SF_BANDS   14
#define SF_MARCH   28
#define SF_D0      0.5      // pc, start of the glow / dust march
#define SF_DMAX    40000.0  // pc, end of it (past the far edge of the disk)
#define SF_LATTICE 2.5e-3   // rad, direction-lattice cell for the far stars (<= 1.6e5 per sr per band)
// Star width (Gaussian sigma) in units of the ray's footprint, which is half a pixel: 1 = 0.5 px.
// A point sampled at pixel centres while the camera moves swings in brightness as it crosses the
// grid: 55x at sigma 0.25 px (the stars strobed), 2.7x at 0.5 px. Flux is conserved, so faint
// stars are broader and dimmer at the peak.
#define SF_PSF     1.0
// Screen-space star width (Gaussian sigma, pixels) of the per-pixel kernel the full render uses
// (SfKernelPixel): the star's image is integrated over the pixel, so its flux is the same
// wherever it falls and only its spread over neighbouring pixels changes.
#define SF_PIXEL_SIGMA 0.4

static const float kSfL[SF_BANDS] = {1.6e-3, 6.4e-3, 0.025, 0.1, 0.4, 1.6, 6.4, 25.0, 100.0, 400.0,
                                     1600.0, 6400.0, 25600.0, 1.0e5};
static const float kSfN[SF_BANDS] = {0.02, 0.02, 0.015, 0.008, 0.004, 0.002, 6e-4, 1.5e-4, 6e-5, 1.5e-5,
                                     3e-6, 5e-7, 1e-7, 3e-8};
static const float kSfT[SF_BANDS] = {2900.0, 3100.0, 3400.0, 3800.0, 4700.0, 6000.0, 7500.0, 9500.0,
                                     12000.0, 15000.0, 19000.0, 24000.0, 30000.0, 35000.0};
static const float kSfGiant[SF_BANDS] = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.3, 0.6, 0.5, 0.3, 0.3, 0.3, 0.3};
static const float kSfGiantT[SF_BANDS] = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 4800.0, 4500.0, 4200.0,
                                          4000.0, 3800.0, 3600.0, 3500.0};

// Per band, from SfDiscRadiance and SfRadiusPc over the band's members exactly as the stars
// below draw them (luminosity Lk 2^(2 i / 255 - 1), i = 0..255; a giant share kSfGiant at
// kSfGiantT; main sequence T = kSfT (L / Lk)^0.12). GpuShaders.StarfieldBandTablesMatchTheStars
// recomputes both on the GPU and prints the values if they drift.
//   kSfJ: the mean flux of one star at 1 pc, 0.8 pi R^2 B(T) (pc^2 x disc radiance): the glow
//         of n stars per pc^3 is n J times the column, so the glow carries exactly the light
//         of the stars it stands in for.
//   kSfA: R sqrt(0.4 max(B)) of the band's brightest member (pc): a point of it seen through a
//         Gaussian of sigma (rad) peaks at (A / (d sigma))^2, so it falls below a radiance eps
//         beyond d = A sqrt(gain / eps) / sigma.
static const float3 kSfJ[SF_BANDS] = {
    float3(3.494887e-16, 2.420139e-16, 1.487374e-16), float3(1.831765e-15, 1.315364e-15, 8.763713e-16),
    float3(9.825317e-15, 7.404215e-15, 5.395396e-15), float3(5.310889e-14, 4.229483e-14, 3.351198e-14),
    float3(3.050288e-13, 2.679095e-13, 2.378115e-13), float3(1.390809e-12, 1.352774e-12, 1.308658e-12),
    float3(5.201870e-12, 5.334511e-12, 5.822591e-12), float3(1.706584e-11, 1.721288e-11, 1.860051e-11),
    float3(6.081383e-11, 5.655179e-11, 5.575794e-11), float3(1.870572e-10, 1.733169e-10, 1.726406e-10),
    float3(4.813715e-10, 4.609482e-10, 4.849388e-10), float3(1.453908e-09, 1.331667e-09, 1.337502e-09),
    float3(4.472946e-09, 3.898498e-09, 3.691442e-09), float3(1.500598e-08, 1.263086e-08, 1.140281e-08)};
static const float kSfA[SF_BANDS] = {1.151074e-08, 2.595427e-08, 5.892594e-08, 1.339974e-07, 3.094518e-07,
                                     6.383486e-07, 1.302423e-06, 2.375334e-06, 4.558599e-06, 8.612269e-06,
                                     1.640342e-05, 3.091306e-05, 5.752175e-05, 1.090507e-04};

// Mean of smoothstep(a, b, x) over x in [x0, x1] (exact: the integral of the cubic). The glow
// is summed over long log-spaced segments; weighting each by its mid-point value of the fade
// would not be complementary to the per-star fade 1 - smoothstep(a, b, d).
float SfFadeMean(float a, float b, float x0, float x1)
{
    if (b <= a)
        return 1.0;
    float w  = b - a;
    float t0 = saturate((x0 - a) / w), t1 = saturate((x1 - a) / w);
    float i0 = w * (t0 * t0 * t0 - 0.5 * t0 * t0 * t0 * t0) + max(x0 - b, 0.0);
    float i1 = w * (t1 * t1 * t1 - 0.5 * t1 * t1 * t1 * t1) + max(x1 - b, 0.0);
    return saturate((i1 - i0) / max(x1 - x0, 1e-30));
}

// Disc radiance of a photosphere at T, on the sun disc's scale (600 at 5772 K): the
// V-band (550 nm) Planck ratio times the blackbody hue at unit luminance.
float3 SfDiscRadiance(float T)
{
    float t  = T / 100.0;
    float r, g, b;
    if (t <= 66.0) { r = 1.0; g = (99.4708025861 * log(t) - 161.1195681661) / 255.0; }
    else { r = 329.698727446 * pow(t - 60.0, -0.1332047592) / 255.0;
           g = 288.1221695283 * pow(t - 60.0, -0.0755148492) / 255.0; }
    if (t >= 66.0) b = 1.0;
    else if (t <= 19.0) b = 0.0;
    else b = (138.5177312231 * log(t - 10.0) - 305.0447927307) / 255.0;
    float3 hue = saturate(float3(r, g, b));
    float  lum = max(dot(hue, float3(0.2126, 0.7152, 0.0722)), 1e-4);
    float  v   = (exp(26160.0 / 5772.0) - 1.0) / (exp(min(26160.0 / T, 80.0)) - 1.0);
    return hue * (600.0 * v / lum);
}

// Radius in parsecs of a star of L (Lsun) and T (K).
float SfRadiusPc(float L, float T)
{
    float s = 5772.0 / T;
    return 2.2546e-8 * sqrt(L) * s * s;
}

// Galaxy frame: x = position relative to the hole (pc). Returns the star density
// relative to the hole's neighbourhood (1 here) and the dust density (1 = the local
// mid-plane mean) in .y.
float2 SfGalaxy(float3 x)
{
    const float R0 = 8200.0, Z0 = 20.0;
    float3 c  = SkyCentre();
    float3 n  = SkyPole();
    float3 gc = x - R0 * c;                         // from the galactic centre
    float  z  = dot(x, n) + Z0;                     // height above the plane
    float3 pl = gc - dot(gc, n) * n;
    float  r  = length(pl);
    float  rs = length(gc);
    float  az = abs(z);

    float edge  = 1.0 / (1.0 + exp((r - 15000.0) / 600.0));      // the disk ends near 15 kpc
    float thin  = exp(-(r - R0) / 2600.0) * exp(-(az - Z0) / 300.0);
    float thick = 0.12 * exp(-(r - R0) / 3600.0) * exp(-(az - Z0) / 900.0);
    float bulge = 400.0 * exp(-pow(rs / 700.0, 1.5));
    float stars = (thin + thick) * edge / 1.12 + bulge;

    float dust  = exp(-(r - R0) / 3200.0) * exp(-(az - Z0) / 100.0) * edge;
    return float2(stars, dust);
}

// Patchy dust: lanes and holes at 30 .. 300 pc.
float SfDustPatch(float3 x, uint seed)
{
    float f = SkyFbm(x / 120.0, 3, seed ^ 0x51f15e5du);
    float p = saturate(0.55 + 1.6 * f);
    return 2.2 * p * p;
}

// Weight of a far-lattice cell whose hashed number is u (uniform in [0, 1)) when a cell carries a
// star with probability `accept`. accept depends on where the observer is, so a hard u < accept
// switched stars on and off at full brightness as the camera moved. Instead the star fades in
// over the top quarter of the accepted range (a stable hashed alpha): saturate((accept - u) /
// (0.25 accept)) has the mean 0.875 accept over u, so dividing by 0.875 keeps the expected light
// equal to accept stars of full flux.
float SfLatticeWeight(float u, float accept)
{
    return u < accept ? saturate((accept - u) / (0.25 * accept)) / 0.875 : 0.0;
}

// --- How a point of light at a sky offset from the evaluated direction lands in the image.
//
// The lens map near a pixel is linear: a sky offset D (radians, tangent to the direction)
// is the screen offset uv (pixels) with D = J uv, J = (jx jy) = d(sky direction) / d(pixel).
// A star of flux F seen through it is magnified by 1 / |det J| (per pixel area), so the
// pixel's mean radiance is F W(uv) / |det J|, with W the share of its image that lands in the
// pixel: an isotropic screen Gaussian (variance s2) integrated over the pixel box. W summed
// over all pixels is 1 wherever the image falls, so the flux is conserved under sub-pixel
// motion, and a parity-flipped image (det J < 0) works unchanged. The star's own angular
// radius R adds R^2 / 4 per axis on the sky (the variance of a uniform disc), i.e.
// (R^2 / 4) (J^T J)^-1 on the screen: near a caustic, where det J -> 0, the image then
// spreads along the squeezed axis instead of growing without bound.
//
// The point kernel (box = 0) is the old per-ray one: an isotropic sky Gaussian of sigma,
// evaluated at the ray's direction (J = sigma times an orthonormal basis, s2 = 1).
struct SfKernel
{
    float3 jx;       // sky offset per pixel step in x (rad)
    float3 jy;       // sky offset per pixel step in y (rad)
    float  g00;      // (J^T J)^-1
    float  g01;
    float  g11;
    float  invDet;   // 1 / |det J| (per steradian, for a unit pixel)
    float  s2;       // screen variance of the star image (px^2)
    float  box;      // 1 = integrated over the pixel box, 0 = point value
    float  cull;     // sky radius (rad) beyond which a point star adds nothing
    float  pxSky;    // sqrt |det J|: one pixel on the sky (rad, geometric mean)
    float  edgeW;    // anti-aliasing width of a resolved disc's edge (rad)
    float  sigVis;   // sky sigma (rad) of a Gaussian with the same peak: a centred star's pixel
                     // radiance is flux / (2 pi sigVis^2)
};

// erf (Abramowitz and Stegun 7.1.26, |error| < 1.5e-7). HLSL has none.
float SfErf(float x)
{
    float ax = abs(x);
    float t  = 1.0 / (1.0 + 0.3275911 * ax);
    float y  = 1.0 - t * (0.254829592 + t * (-0.284496736 + t * (1.421413741 + t * (-1.453152027 + t * 1.061405429))))
                   * exp(-ax * ax);
    return x < 0.0 ? -y : y;
}

// Share of a 1D Gaussian (centre u, variance v) inside [-0.5, 0.5].
float SfBox1(float u, float v)
{
    float k = rsqrt(2.0 * v);
    return 0.5 * (SfErf((u + 0.5) * k) - SfErf((u - 0.5) * k));
}

// The old per-ray kernel: an isotropic Gaussian of sigma (rad) on the sky around dir.
SfKernel SfKernelPoint(float3 dir, float sigma)
{
    float3 e1 = normalize(cross(dir, abs(dir.z) < 0.9 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0)));
    float3 e2 = cross(dir, e1);
    SfKernel K;
    K.jx = e1 * sigma;
    K.jy = e2 * sigma;
    K.g00 = 1.0 / (sigma * sigma);
    K.g01 = 0.0;
    K.g11 = K.g00;
    K.invDet = K.g00;
    K.s2 = 1.0;
    K.box = 0.0;
    K.cull = 5.0 * sigma;
    K.pxSky = sigma;
    K.edgeW = 2.0 * sigma;
    K.sigVis = sigma;
    return K;
}

// The per-pixel kernel: the lens map's Jacobian (jx, jy, rad per pixel) and a screen
// Gaussian of sigma s (px) integrated over the pixel. ok = false if J is degenerate.
SfKernel SfKernelPixel(float3 jx, float3 jy, float s, out float ok)
{
    float a = dot(jx, jx), b = dot(jx, jy), c = dot(jy, jy);
    float det = a * c - b * b;
    ok = (det > 1e-6 * (a + c) * (a + c) && det > 1e-36) ? 1.0 : 0.0;
    det = max(det, 1e-36);
    SfKernel K;
    K.jx = jx;
    K.jy = jy;
    K.g00 = c / det;
    K.g01 = -b / det;
    K.g11 = a / det;
    K.invDet = rsqrt(det);
    K.s2 = s * s;
    K.box = 1.0;
    // Largest singular value of J: the most a pixel step moves on the sky. The image's
    // weight is below ~1e-6 past 5 sigma beyond the pixel's half diagonal.
    float smax = sqrt(0.5 * (a + c) + sqrt(max(0.25 * (a - c) * (a - c) + b * b, 0.0)));
    K.cull = smax * (5.0 * s + 0.75);
    K.pxSky = sqrt(sqrt(det));
    K.edgeW = K.pxSky;
    float w0 = SfBox1(0.0, K.s2);
    K.sigVis = K.pxSky * rsqrt(6.2831853 * w0 * w0);
    return K;
}

// Weight (per unit flux, per steradian) of a point star at sky offset D (3D, tangent to the
// evaluated direction) with angular radius angR.
float SfStarWeight(SfKernel K, float3 D, float angR)
{
    float2 r  = float2(dot(K.jx, D), dot(K.jy, D));
    float2 uv = float2(K.g00 * r.x + K.g01 * r.y, K.g01 * r.x + K.g11 * r.y);
    float  q  = 0.25 * angR * angR;
    float  vx = K.s2 + q * K.g00;
    float  vy = K.s2 + q * K.g11;
    float  w;
    if (K.box > 0.5)
        w = SfBox1(uv.x, vx) * SfBox1(uv.y, vy);
    else
        w = exp(-0.5 * (uv.x * uv.x / vx + uv.y * uv.y / vy)) * rsqrt(vx * vy) / 6.2831853;
    return w * K.invDet;
}

// Add a star of radiance B (its disc) and angular radius angR at sky offset D, angle theta
// from the evaluated direction. Below a pixel (or the point kernel's sigma) it is a point of
// flux 0.8 pi angR^2 B (limb darkened); from one to two pixels across it fades into an
// opaque limb-darkened disc. Both carry the same flux, so the switch is continuous.
void SfAddStar(SfKernel K, inout float3 sum, float3 D, float theta, float angR, float3 B)
{
    float bd = smoothstep(1.0, 2.0, angR / K.pxSky);
    if (bd > 0.0)   // first, so that the disc hides what lies behind it but not its own point part
    {
        float edge = saturate((angR - theta) / K.edgeW + 0.5);
        float qq   = min(theta / angR, 1.0);
        float mu   = sqrt(max(1.0 - qq * qq, 0.0));
        sum = lerp(sum, B * (1.0 - 0.6 * (1.0 - mu)), edge * bd);   // opaque disc
    }
    if (bd < 1.0)
        sum += B * ((1.0 - bd) * 0.8 * 3.14159265 * angR * angR * SfStarWeight(K, D, angR));
}

// --- Generated stars near the camera (Source/Universe/NearStars.h). They are real stars with
// a position, luminosity and temperature, binned by direction on a cube map and read from
// a buffer by device address; inside nearPc the hashed stars below are skipped, so each
// star is drawn once. near = (radius pc, bins per face side, buffer address low, high bits).
uint NearStarBin(float3 d, int bins)
{
    float3 a = abs(d);
    int face; float u, v, m;
    if (a.x >= a.y && a.x >= a.z)  { face = d.x >= 0.0 ? 0 : 1; m = a.x; u = d.y; v = d.z; }
    else if (a.y >= a.z)           { face = d.y >= 0.0 ? 2 : 3; m = a.y; u = d.x; v = d.z; }
    else                           { face = d.z >= 0.0 ? 4 : 5; m = a.z; u = d.x; v = d.y; }
    m = max(m, 1e-30);
    int iu = clamp(int(floor((u / m * 0.5 + 0.5) * float(bins))), 0, bins - 1);
    int iv = clamp(int(floor((v / m * 0.5 + 0.5) * float(bins))), 0, bins - 1);
    return uint(face * bins * bins + iv * bins + iu);
}

// params0 = (pc per world unit, brightness gain, seed, > 0 on)
// params1 = (dust gain, glow gain, reach in cells, vis = sqrt(gain / eps): the visibility limit,
//            eps the faintest pixel radiance worth drawing a star for; 0 = none)
// originPc = the observer's position in the field (pc); dir = the ray's direction at infinity.
// (Camera motion around the hole is ~1e-5 pc for a Sgr A*-sized hole: no visible parallax,
// so the hole's own position stands in for the camera's.)
// footprint = the ray's footprint radius on the sky (rad): it splits the far stars between
// points and glow. K = how a point star lands in the image (SfKernel).
float3 StarfieldSkyK(float3 originPc, float3 dir, float footprint, SfKernel K, float4 params0, float4 params1,
                     float4 nearStars, float4 nearShift = float4(0.0, 0.0, 0.0, 0.0))
{
    float  gain   = params0.y;
    uint   seed   = (uint) params0.z;
    float  cells  = max(params1.z, 1.0);
    float  vis    = params1.w;
    float3 o      = originPc;
    float  coneTan = tan(min(K.cull + 0.01, 1.5));       // the cone a star can be drawn in

    // --- March the galaxy along the ray (log-spaced): dust optical depth to each sample
    // and the star column per segment, for the glow and the per-star extinction.
    float  ratio = pow(SF_DMAX / SF_D0, 1.0 / float(SF_MARCH));
    float  tauV[SF_MARCH + 1];
    float  gdd[SF_MARCH];                           // star density x length of each segment (pc)
    float3 ext[SF_MARCH];                           // dust transmission to its middle (R, V, B)
    float  dmid[SF_MARCH];
    tauV[0] = 0.0;
    float d0 = SF_D0;
    [loop] for (int i = 0; i < SF_MARCH; ++i)
    {
        float d1  = d0 * ratio;
        float dm  = sqrt(d0 * d1);
        float2 g  = SfGalaxy(o + dir * dm);
        float dust = g.y * SfDustPatch(o + dir * dm, seed) * params1.x;
        float dtau = 0.92e-3 * dust * (d1 - d0);       // 1 mag/kpc in V at density 1
        float tauMid = tauV[i] + 0.5 * dtau;
        float3 T  = exp(-tauMid * float3(0.75, 1.0, 1.32));   // A_R, A_V, A_B
        gdd[i]  = g.x * (d1 - d0);
        ext[i]  = T;
        dmid[i] = dm;
        tauV[i + 1] = tauV[i] + dtau;
        d0 = d1;
    }

    float3 sum = float3(0.0, 0.0, 0.0);
    float  logRatio = log(ratio);

    float sqrtRatio = sqrt(ratio);
    [loop] for (int k = 0; k < SF_BANDS; ++k)
    {
        float n     = kSfN[k];
        float C     = pow(0.5 / n, 1.0 / 3.0);             // pc, ~half a star per cell here
        // Draw distance: the reach setting, but no farther than the band's brightest star is
        // visible (above eps through this kernel; vis = sqrt(gain / eps), 0 = no limit) or than
        // the kernel (3 sigma) stays within 0.1 cell of the ray, the margin the DDA below keeps
        // to the cell walls. Stars past it are glow (and far points); under half a cell the
        // walk is skipped and the band is all glow.
        float reach = cells * C;
        float reachCap = min(reach, 0.1 * C / (3.0 * K.sigVis));
        // Visibility-limited: past the draw distance even this band's brightest star is below eps,
        // so its far lattice points are invisible too and are left in the glow (which carries
        // their light): without this the whole line of sight counts as "beyond reach" and the
        // lattice below is evaluated for every faint band.
        float reachVis = vis > 0.0 ? kSfA[k] * vis / K.sigVis : 1e30;
        bool  visLimited = reachVis < reachCap;
        reach = min(reachCap, reachVis);
        bool  walk  = reach >= 0.5 * C;
        if (!walk) reach = 0.0;
        float Lk    = kSfL[k];
        float T0    = kSfT[k];
        float3 Jk   = kSfJ[k];                              // mean flux of the band's stars at 1 pc

        // Far stars: the band's stars beyond what is drawn one by one in 3D (complementary
        // fade). Along this ray they number N = n * integral(w rho d^2 dd) per steradian and
        // carry F = n * J * integral(w rho T dd) per steradian. As many as the direction
        // lattice below can hold are drawn as points, each at a distance sampled from
        // where they lie along the ray (so its brightness and reddening are its own); the
        // rest, and everything once a pixel spans several lattice cells, is smooth glow.
        float3 glow  = float3(0.0, 0.0, 0.0);
        float  count = 0.0;
        float  cnt[SF_MARCH];
        [loop] for (int i = 0; i < SF_MARCH; ++i)
        {
            float w = SfFadeMean(0.6 * reach, reach, dmid[i] / sqrtRatio, dmid[i] * sqrtRatio);
            glow    += gdd[i] * w * ext[i];
            cnt[i]   = gdd[i] * w * dmid[i] * dmid[i];
            count   += cnt[i];
        }
        float  Nsr     = n * count;                       // far stars per steradian here
        float  latCell = SF_LATTICE;                      // radians
        float  accept  = min(Nsr * latCell * latCell, 1.0);
        float  resolved = 1.0 - smoothstep(0.15, 0.30, footprint / latCell);
        if (visLimited) resolved = 0.0;                   // invisible far points: all glow
        float  drawn   = Nsr > 0.0 ? accept / (Nsr * latCell * latCell) : 0.0;   // share drawn as points
        sum += Jk * n * glow * (1.0 - resolved * drawn) * params1.y;
        if (resolved > 0.0 && accept > 0.0)
        {
            // Direction lattice (as SkyModel.hlsli SkyStars): cells of side latCell on a
            // 3D grid; a cell carries a star when its hashed point lands in the unit shell.
            // Point kernel: 3 sigma of the point spread stays inside half a cell (no clipped
            // tails) over the 2 x 2 x 2 cells nearest the ray. The pixel kernel is wider (a
            // pixel box plus its Gaussian) and walks the 3 x 3 x 3 cells around the ray's own.
            bool     pixK  = K.box > 0.5;
            float    fsig  = clamp(SF_PSF * footprint, 1.0e-7, 0.16 * latCell);
            SfKernel KL    = K;
            if (!pixK) KL  = SfKernelPoint(dir, fsig);
            float    lcull = pixK ? K.cull : 3.0 * fsig;
            int      side  = pixK ? 3 : 2;
            float3   b     = pixK ? floor(dir / latCell) - 1.0 : floor(dir / latCell - 0.5);
            uint     fsalt = seed * 0x2c1b3c6du + uint(k) * 0x297a2d39u + 0x7f4a7c15u;
            [loop] for (int c = 0; c < side * side * side; ++c)
            {
                int ix = int(b.x) + c % side, iy = int(b.y) + (c / side) % side, iz = int(b.z) + c / (side * side);
                uint h  = SkyHashU(uint(ix) * 0x8da6b343u ^ uint(iy) * 0xd8163841u ^ uint(iz) * 0xcb1ab31fu ^ fsalt);
                uint h2 = SkyHashU(h ^ 0x68bc21ebu);
                float3 q = (float3(ix, iy, iz) + float3(float(h & 1023u), float((h >> 10) & 1023u),
                                                        float((h >> 20) & 1023u)) / 1024.0) * latCell;
                float ql = length(q);
                if (abs(ql - 1.0) > 0.5 * latCell) continue;
                float  aw = SfLatticeWeight(float(h2 & 0xffffu) / 65536.0, accept);
                if (aw <= 0.0) continue;
                float3 dd = q / ql - dir;
                if (dot(dd, dd) > lcull * lcull) continue;

                // Its distance: inverse CDF of where the band's far stars lie along the ray.
                uint  h3 = SkyHashU(h2 ^ 0x9e3779b9u);
                float u  = (float(h3 & 0xffffu) + 0.5) / 65536.0 * count;
                int   j  = 0;
                float acc = 0.0;
                [loop] for (; j < SF_MARCH - 1; ++j)
                {
                    if (acc + cnt[j] >= u) break;
                    acc += cnt[j];
                }
                float fj   = saturate((u - acc) / max(cnt[j], 1e-30));
                float dist = dmid[j] * exp2((fj - 0.5) * log2(ratio));   // spread within the segment

                float  L  = Lk * exp2(2.0 * float((h3 >> 16) & 255u) / 255.0 - 1.0);
                bool   gi = float((h3 >> 24) & 255u) / 256.0 < kSfGiant[k];
                float  T  = gi ? kSfGiantT[k] : T0 * pow(L / Lk, 0.12);
                float  R  = SfRadiusPc(L, T);
                float  flux = 0.8 * 3.14159265 * (R / dist) * (R / dist);
                sum += SfDiscRadiance(T) * ext[j] * (flux * SfStarWeight(KL, dd, 0.0) * aw * resolved * params1.y);
            }
        }

        // Individual stars: walk the band's grid.
        if (!walk) continue;
        float3 p    = o / C;
        int3   cell = int3(floor(p));
        int3   stp  = int3(dir.x >= 0.0 ? 1 : -1, dir.y >= 0.0 ? 1 : -1, dir.z >= 0.0 ? 1 : -1);
        float3 inv  = float3(abs(dir.x) > 1e-12 ? 1.0 / dir.x : 1e30,
                             abs(dir.y) > 1e-12 ? 1.0 / dir.y : 1e30,
                             abs(dir.z) > 1e-12 ? 1.0 / dir.z : 1e30);
        float3 tMax = (float3(cell) + float3(stp > 0) - p) * inv * C;
        float3 tDel = abs(inv) * C;
        uint   salt = seed * 0x9e3779b9u + uint(k) * 0x85ebca6bu;
        // Through a ball of `reach` a ray crosses at most ~3 x reach / C cells (+2 slack).
        int steps = min(int(3.0 * reach / C) + 2, 26);
        [loop] for (int s = 0; s < steps; ++s)
        {
            uint h = SkyHashU(uint(cell.x) * 0x8da6b343u ^ uint(cell.y) * 0xd8163841u
                              ^ uint(cell.z) * 0xcb1ab31fu ^ salt);
            uint h2 = SkyHashU(h ^ 0x68bc21ebu);
            float3 f = float3(float(h2 & 1023u), float((h2 >> 10) & 1023u), float((h2 >> 20) & 1023u)) / 1023.0;
            float3 q = (float3(cell) + 0.1 + 0.8 * f) * C;    // 0.1 cell from the walls
            float3 v = q - o;
            float  t = dot(v, dir);
            float  d = length(v);
            // The cheap test first: almost no cell is within the ray's cone, and the angle and
            // the galaxy density (exp, pow) are only needed for those. perp / t = tan(theta).
            float perp = length(v - t * dir);
            if (t > 0.0 && d < reach && d >= nearStars.x && perp < t * coneTan)
            {
                float theta = atan2(perp, t);
                float acc   = 0.5 * SfGalaxy(q).x;                       // occupancy here
                if (float(h & 0xffffu) / 65536.0 < acc)
                {
                    uint  h3 = SkyHashU(h2 ^ 0x9e3779b9u);
                    float L  = Lk * exp2(2.0 * float(h3 & 255u) / 255.0 - 1.0);
                    bool  gi = float((h3 >> 8) & 255u) / 256.0 < kSfGiant[k];
                    float T  = gi ? kSfGiantT[k] : T0 * pow(L / Lk, 0.12);
                    float R  = SfRadiusPc(L, T);
                    float angR = R / d;
                    float fade = 1.0 - smoothstep(0.6 * reach, reach, d);

                    // Extinction to the star, from the march.
                    float fi  = clamp(log(max(d, SF_D0) / SF_D0) / logRatio, 0.0, float(SF_MARCH));
                    int   i0  = min(int(fi), SF_MARCH - 1);
                    float tau = lerp(tauV[i0], tauV[i0 + 1], fi - float(i0));
                    float3 ext = exp(-tau * float3(0.75, 1.0, 1.32));
                    float3 B   = SfDiscRadiance(T) * ext * fade;
                    SfAddStar(K, sum, (v - t * dir) / d, theta, angR, B);
                }
            }

            if (tMax.x < tMax.y && tMax.x < tMax.z)
            {
                if (tMax.x > reach) break;
                cell.x += stp.x; tMax.x += tDel.x;
            }
            else if (tMax.y < tMax.z)
            {
                if (tMax.y > reach) break;
                cell.y += stp.y; tMax.y += tDel.y;
            }
            else
            {
                if (tMax.z > reach) break;
                cell.z += stp.z; tMax.z += tDel.z;
            }
        }
    }
    // The generated stars near the camera: those in this ray's bin and the bins within its
    // footprint (3 x 3 samples a footprint apart, each bin visited once).
    if (nearStars.x > 0.0)
    {
        int    nb    = int(nearStars.y);
        uint64_t base = (uint64_t(asuint(nearStars.w)) << 32) | uint64_t(asuint(nearStars.z));
        uint64_t starBase = base + uint64_t(((uint(6 * nb * nb + 2) + 3u) / 4u) * 16u);
        // nearShift.w: the most a star's direction can have drifted from its bin since the build (rad); the
        // bins the ray reads widen by it so a star that crossed its bin's edge is still found.
        float  pad   = min(K.cull + 0.001, 0.03) + nearShift.w;
        float3 e1    = normalize(cross(dir, abs(dir.z) < 0.9 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0)));
        float3 e2    = cross(dir, e1);
        uint   seen[10];
        int    nseen = 0;
        // The nine neighbour bins, then the list of close stars (bin 6 nb^2), which every ray walks.
        [loop] for (int bk = 0; bk < 10; ++bk)
        {
            int bi = bk % 3 - 1, bj = (bk / 3) % 3 - 1;
            uint bin = bk == 9 ? uint(6 * nb * nb)
                               : NearStarBin(normalize(dir + pad * (float(bi) * e1 + float(bj) * e2)), nb);
            bool dup = false;
            for (int q = 0; q < nseen; ++q) dup = dup || (seen[q] == bin);
            if (dup) continue;
            seen[nseen++] = bin;

            uint s0 = vk::RawBufferLoad<uint>(base + uint64_t(bin) * 4ull, 4);
            uint s1 = vk::RawBufferLoad<uint>(base + uint64_t(bin) * 4ull + 4ull, 4);
            [loop] for (uint si = s0; si < s1; ++si)
            {
                float4 A = vk::RawBufferLoad<float4>(starBase + uint64_t(si) * 32ull, 16);
                float3 v = A.xyz - nearShift.xyz;     // stored from where the stars were built; the observer has moved on
                float  t = dot(v, dir);
                if (t <= 0.0) continue;
                float  d = length(v);
                if (d > nearStars.x) continue;    // the build covers a margin past the radius; the hashed stars own it
                float3 w = v - t * dir;
                float  theta = atan2(length(w), t);
                float  Tk = vk::RawBufferLoad<float>(starBase + uint64_t(si) * 32ull + 16ull, 4);
                float  R  = SfRadiusPc(A.w, Tk);
                float  angR = R / d;
                if (theta > K.cull + 2.5 * angR) continue;

                float fi  = clamp(log(max(d, SF_D0) / SF_D0) / logRatio, 0.0, float(SF_MARCH));
                int   i0  = min(int(fi), SF_MARCH - 1);
                float tau = lerp(tauV[i0], tauV[i0 + 1], fi - float(i0));
                float3 B  = SfDiscRadiance(Tk) * exp(-tau * float3(0.75, 1.0, 1.32));
                SfAddStar(K, sum, w / d, theta, angR, B);
            }
        }
    }
    return sum * gain;
}

// The sky along one ray: every star seen through an isotropic Gaussian of the ray's
// footprint (sigma = SF_PSF x footprint) around dir.
float3 StarfieldSky(float3 originPc, float3 dir, float footprint, float4 params0, float4 params1, float4 nearStars,
                    float4 nearShift = float4(0.0, 0.0, 0.0, 0.0))
{
    return StarfieldSkyK(originPc, dir, footprint, SfKernelPoint(dir, max(SF_PSF * footprint, 1e-9)), params0,
                         params1, nearStars, nearShift);
}

#endif // FLATSPACE_STARFIELD_HLSLI
