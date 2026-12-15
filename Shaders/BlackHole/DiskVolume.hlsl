// BlackHole/DiskVolume.hlsl - the accretion disk as a 3D plasma volume
// (emission + absorption, no scattered light yet).
//
// The thin sheet (GeodesicKS plane crossing + DiskCoin) stops a ray at z = 0 with
// probability = opacity. Here the gas has vertical extent and the ray integrates through
// it, front to back from the camera, accumulating
//     col += T * S * (1 - exp(-dtau)),   T *= exp(-dtau)
// with S the same source function the sheet uses (ShadeDiskG: blackbody hue at g T,
// bolometric g^4). In the optically thick limit this reproduces the sheet image; thin gas
// is translucent, and a ray that grazes the gas twice (near-critical, photon ring)
// collects emission on both passes.
//
// Selected by diskLook2.w = H/r (scale height over radius); <= 0 keeps the thin sheet.
//
// Plasma scattering (diskLook3.x = "plasma scattering" s in 0..1): the extinction is split into
// absorption and electron scattering. Hot inner gas scatters (Thomson, grey) far more than
// it absorbs; cool outer gas absorbs (Kramers, kappa_abs ~ rho T^-3.5). In a scattering-
// dominated atmosphere the source function falls below the blackbody near the surface
// (the photons we see were thermalized deeper and random-walked out): the Eddington
// solution for a scattering + absorbing slab with thermal source B (Mihalas, Stellar
// Atmospheres) gives, at vertical optical depth tau from the surface,
//     S / B = 1 - (1 - eps) exp(-sqrt(3 eps) tau) / (1 + sqrt(eps)),  eps = absorption fraction
// -> 1 deep inside, -> ~sqrt(eps) at the surface. A diluted blackbody of the same flux has
// a HIGHER colour temperature, f = (S/B)^-1/4: eps = 0.01 gives f ~ 1.8, the colour
// correction real disk spectra show (f_col ~ 1.7). So the hot, scattering inner gas turns
// bluer and milkier while the cool outer gas stays a red-amber absorbing blackbody.
// Brightness is NOT diluted: the disk's T(r) is an EFFECTIVE temperature, fixed by the
// energy it dissipates (flux = sigma T_eff^4). Scattering moves the thermalization deeper,
// where the gas is hotter, T_gas = f T_eff, and D f^4 = 1 cancels the dilution: same flux,
// higher colour temperature (I_nu = B_nu(f T_eff) / f^4). Only beyond the f = 1.8 cap does
// extreme scattering start to dim.

#ifndef BLACKHOLE_DISK_VOLUME_HLSL
#define BLACKHOLE_DISK_VOLUME_HLSL

#include "KerrSchildKS.hlsl"
#include "DiskPattern.hlsl"
#include "Disk.hlsl"

// All non-negligible gas lies within this many scale heights of the midplane
// (exp(-z^2 / 2H^2) < 3.4e-4 beyond 4 H).
#define VOL_SLAB_SIGMAS 4.0
// Vertical column optical depth = VOL_COLUMN_TAU * opacity scale * gas density. Defined
// per COLUMN, not per unit length, so changing the thickness does not change how
// transparent the disk is seen face-on. 4 makes the dense streaks opaque (tau ~ 2-4)
// and leaves the gaps and outer wisps translucent, like the sheet's opacity law.
#define VOL_COLUMN_TAU 4.0
// Absorption fraction eps = x / (1 + x), x = 10^(2 - 4.5 s) * density * (T / T_peak)^-3.5
// (s = 0 skips the model entirely: pure absorption). Dense gas at the temperature peak:
// s = 0.5 -> eps ~ 0.36 (mild colour shift); s = 1 -> eps ~ 3e-3, ~300x more scattering than
// absorption (colour factor at its 1.8 cap). The cool outskirts stay absorbing either way.
#define VOL_EPS_LOG_MAX 2.0
#define VOL_EPS_LOG_SPAN 4.5
// Stop integrating once this little of the background can still show through.
#define VOL_T_MIN 1e-3
// Density samples per integrator step inside the gas, jittered along the step. A step
// climbs at most H/2 and travels at most 2.5 H (VolumeStepCap). The float32 preview / VR
// tracer takes 2 (its noise is cleaned up by the reconstruction); the full render takes 4.
// The float32 tracer also drops the two finest octaves of the streaks and one of the
// filaments inside the gas: detail near its pixel size, and most of what the gas costs
// there. The gas is a sum over many samples along the ray, which blurs that detail anyway.
#ifdef KS_FP32
#define VOL_SUBSAMPLES  2
#define VOL_OCT_STREAKS 4
#define VOL_OCT_FIL     3
#define VOL_OCT_BILLOW  3
#else
#define VOL_SUBSAMPLES  4
#define VOL_OCT_STREAKS 6
#define VOL_OCT_FIL     4
#define VOL_OCT_BILLOW  4
#endif

bool  DiskVolumeOn(float4 look2)          { return look2.w > 0.0; }
float VolumeScaleHeight(float r, float hr) { return max(hr * r, 1e-3); }

// Vertical structure: billows that vary over ~1 scale height, so the gas reads as a cloud
// rather than the 2D streak texture extruded. Sampled in the same Keplerian-sheared
// azimuth as DiskDensity, so the billows are wound into the same spiral.
// Returns the raw noise; the caller turns it into the density factor and the pattern warp.
float VolumeBillowNoise(float x, float y, float z, float r, float H, float rInner, float4 look, float4 look2)
{
    float rn  = r / max(rInner, 1e-3);
    float phi = atan2(y, x);                     // r >= rInner > 0, never atan2(0,0)
    float u   = DiskShearAzimuth(phi, rn, look2.x);
    return SkyFbm(float3(cos(u) * 3.1, sin(u) * 3.1 + 0.85 * z / H, r * 0.9), VOL_OCT_BILLOW, 1301u);  // ~[-1,1], mean 0
}

// Redshift factor at an arbitrary point, from the traced momentum P (covariant, unit
// locally measured camera frequency) and the gas 4-velocity. Gas on circular orbits with
// angular velocity Omega(r): a Boyer-Lindquist circular orbit has the same u^t and u^phi
// in Kerr-Schild (the coordinate maps differ by functions of r only), and d/dphi at fixed
// (r, theta) is (-y, x, 0) in KS Cartesian, so u = u^t (1, -Omega y, Omega x, 0).
//     g = nu_obs / nu_gas = 1 / |P . u_gas|
// In the plane this equals DiskRedshift (P_t + Omega P_phi = E (1 - Omega lambda)); off the
// plane it stays defined, which the lambda-based formula is not. Returns 0 where no such
// orbit exists (u would not be timelike).
double VolumeRedshift(double3 p, double4 P, double r, double M, double a, double dir)
{
    KSPoint k = EvalKS(p, M, a);
    double Omega = KeplerOmegaKS(r, M, a, dir);
    double4 v    = double4(1.0, -Omega * p.y, Omega * p.x, 0.0);
    double  lv   = SumDot(k.l_dn, v);
    double  norm = -(EtaDot(v, v) + k.f * lv * lv);
    if (norm <= 0.0) return 0.0;
    double pu = abs(SumDot(P, v)) / SqrtKS(norm);
    return (pu > 1e-12) ? 1.0 / pu : 0.0;
}

// erfc for x >= 0 (Abramowitz & Stegun 7.1.26, |error| < 1.5e-7).
float VolumeErfc(float x)
{
    float t = 1.0 / (1.0 + 0.3275911 * x);
    float poly = t * (0.254829592 + t * (-0.284496736 + t * (1.421413741 + t * (-1.453152027 + t * 1.061405429))));
    return poly * exp(-x * x);
}

// Scattering-atmosphere source function relative to the blackbody (header), and the
// matching colour-temperature factor. scatterS = diskLook3.x; tauCol = local vertical
// column optical depth; zh = z / H. Returns (radiance scale D f^4, colour factor f).
float2 VolumeThermalization(float scatterS, float densRaw, float tempShape, float tauCol, float zh)
{
    if (scatterS <= 0.0) return float2(1.0, 1.0);
    float tRatio = max(tempShape, 0.05);
    float x   = pow(10.0, VOL_EPS_LOG_MAX - VOL_EPS_LOG_SPAN * saturate(scatterS)) * max(densRaw, 1e-4) * pow(tRatio, -3.5);
    float eps = x / (1.0 + x);
    // Vertical optical depth from this point out to the nearer face of the Gaussian slab.
    float tauV = 0.5 * tauCol * VolumeErfc(abs(zh) * 0.70710678);
    float se   = sqrt(eps);
    float D    = 1.0 - (1.0 - eps) * exp(-sqrt(3.0 * eps) * tauV) / (1.0 + se);
    float f    = clamp(pow(max(D, 1e-4), -0.25), 1.0, 1.8);
    float f2 = f * f;
    return float2(min(D * f2 * f2, 1.0), f);
}

// Affine step cap for the march: inside the slab, at most H/2 of travel per step (so
// VOL_SUBSAMPLES samples land ~H/4 apart); approaching it, never step past its surface
// (otherwise a long step could enter and leave the slab on the same side unseen).
// Inside the slab what must be resolved is the VERTICAL profile (a Gaussian of width H):
// the step may climb or drop at most H/2. A ray travelling along the plane changes height
// slowly, so it may travel further per step, up to 2.5 H (the streaks it crosses there are
// integrated by the jittered sub-samples). Capping the travel itself at H/2, as before,
// made every grazing ray take hundreds of steps: the whole cost of the gas in VR.
double VolumeStepCap(double3 pos, double r, double speed, double vz, double rInner, double rOuter, float hr)
{
    if (r < 0.8 * rInner || r > 1.3 * rOuter) return 1e30;
    double H    = VolumeScaleHeight((float) r, hr);
    double slab = VOL_SLAB_SIGMAS * H;
    double az   = abs(pos.z);
    if (az > slab) return max(az - slab, 0.5 * H) / speed;
    double climb = 0.5 * H / max(abs(vz), 1e-30);       // affine step for H/2 of height
    return min(climb, 2.5 * H / speed);
}

// Integrate the gas along one accepted integrator step, from its start (x0, P0s) to the
// fraction tEnd of the step (1, or where a solid body cut it short). Positions follow the
// cubic Hermite curve through both ends and their velocities v0, v1 (dx/d lambda); the
// momentum is interpolated linearly (the step is short inside the gas).
// The local path length is the gas-frame one, |P.u_gas| d lambda = d lambda / g, so the
// optical depth is frame-correct (alpha_nu dl is invariant).
void DiskVolumeStep(double3 x0, double3 x1, double3 v0, double3 v1, double4 P0s, double4 P1s,
                    double h, double tEnd, double M, double a, KSScene scene,
                    inout float3 col, inout float T)
{
    // The names the body below has always used.
    double rInner     = scene.diskInner;
    double rOuter     = scene.diskOuter;
    float4 look       = scene.diskLook;
    float4 look2      = scene.diskLook2;
    float4 look3      = scene.diskLook3;
    int    debugMode  = scene.diskDebug;
    float4 sunDirSize = scene.sunDirSize;
    float4 sunColor   = scene.sunColor;
    const float hr = look2.w;
    // Quick reject: both ends on the same side of the plane and outside the slab of the
    // larger end radius. (The step cap keeps a step from crossing the slab unseen.)
    double rb = max(KerrRadiusKS(x0, a), KerrRadiusKS(x1, a));
    double slabB = VOL_SLAB_SIGMAS * VolumeScaleHeight((float) rb, hr);
    if (x0.z * x1.z > 0.0 && min(abs(x0.z), abs(x1.z)) > slabB) return;

    // Per-step jitter along the chord (position hash, like DiskCoin): fixed sample
    // spacing would band; jittered, the sub-pixel samples average it into fine noise.
    float jit = DiskCoin((float) x0.x + 0.37 * (float) x0.z, (float) x0.y - 0.61 * (float) x0.z);
    double dLambda = h * tEnd / VOL_SUBSAMPLES;

    [loop] for (int s = 0; s < VOL_SUBSAMPLES; ++s)
    {
        double t = tEnd * ((double) s + jit) / VOL_SUBSAMPLES;
        double3 p = HermitePositionKS(x0, x1, v0, v1, h, t);
        double r = KerrRadiusKS(p, a);
        if (r < rInner || r > rOuter) continue;

        float H    = VolumeScaleHeight((float) r, hr);
        float zh   = (float) p.z / H;
        float vert = exp(-0.5 * zh * zh);
        if (vert < 3.4e-4) continue;

        // The same noise drives two things. As a density factor (mean 1) it makes billows:
        // they redistribute the gas vertically and must not thin it on average. As a radial
        // displacement of the streak lookup (up to 0.9 H, changing over ~1 H in height) it
        // stops the streaks, which know only (r, phi), from standing as vertical walls that
        // read as stacked sheets from inside the gas.
        float bn = VolumeBillowNoise((float) p.x, (float) p.y, (float) p.z, (float) r, H, (float) rInner, look, look2);
        float rw = clamp((float) r + 0.9 * H * saturate(look.z) * bn, (float) rInner, (float) rOuter);
        float wk = rw / (float) r;
        float dens2 = DiskDensityOct((float) p.x * wk, (float) p.y * wk, rw, (float) rInner, (float) rOuter, look, look2,
                                     VOL_OCT_STREAKS, VOL_OCT_FIL);
        if (dens2 <= 0.0) continue;
        float billow = max(1.0 + 0.9 * saturate(look.z) * bn, 0.0);
        // Optical depth takes the UNCLIPPED density, so the mean-1 billows conserve the
        // column; only the emission law (built for 0..1) sees the clipped value.
        float densRaw = dens2 * billow;
        float dens    = saturate(densRaw);

        double4 P = P0s + t * (P1s - P0s);
        double  g = VolumeRedshift(p, P, r, M, a, scene.diskDir);
        if (g <= 0.0) continue;

        // Extinction per unit length: Gaussian vertical profile normalized so the vertical
        // column has optical depth VOL_COLUMN_TAU * opacity * density (sqrt(2 pi) = 2.5066).
        float sigma = VOL_COLUMN_TAU * look.w * densRaw * vert / (2.5066283 * H);
        float dtau  = sigma * (float) (dLambda / g);
        float alpha = 1.0 - exp(-dtau);
        if (alpha <= 0.0) continue;

        float2 th = VolumeThermalization(look3.x, densRaw, DiskTempShape(r, rInner),
                                         VOL_COLUMN_TAU * look.w * densRaw, zh);
        float3 S = ShadeDiskGX(g, r, rInner, dens, debugMode, look, sunDirSize, sunColor, th.y, th.x);
        col += T * alpha * S;
        T   *= 1.0 - alpha;
        if (T < VOL_T_MIN) return;
    }
}

#endif // BLACKHOLE_DISK_VOLUME_HLSL
