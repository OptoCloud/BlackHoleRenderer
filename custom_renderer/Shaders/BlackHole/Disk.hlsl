// BlackHole/Disk.hlsl - thin equatorial accretion-disk emission with the
// relativistic transfer factor g (PLAN_FULL 6.3). Shared by TileTransport
// (final) and SparseTransport (preview). FP64 in the strong field; color in
// float (the Tonemap pass applies exposure).

#ifndef BLACKHOLE_DISK_HLSL
#define BLACKHOLE_DISK_HLSL

// Blackbody temperature (K) -> linear sRGB (Tanner Helland approx; matches the
// CPU Utils/Math.h BlackbodyToRGB used by the analytic preview).
float3 BlackbodyRGB(float kelvin)
{
    float t = kelvin / 100.0;
    float r, g, b;
    if (t <= 66.0) { r = 1.0; g = (99.4708025861 * log(t) - 161.1195681661) / 255.0; }
    else { r = 329.698727446 * pow(t - 60.0, -0.1332047592) / 255.0;
           g = 288.1221695283 * pow(t - 60.0, -0.0755148492) / 255.0; }
    if (t >= 66.0) b = 1.0;
    else if (t <= 19.0) b = 0.0;
    else b = (138.5177312231 * log(t - 10.0) - 305.0447927307) / 255.0;
    return float3(saturate(r), saturate(g), saturate(b));
}

// Angular velocity of the disk's circular equatorial orbit. Which way the disk orbits is its
// own property (diskDirection, s = +1 counterclockwise about +Z, -1 clockwise), not the hole's:
//     Omega = s sqrt(M) / (r^1.5 + s a sqrt(M)).
// s a > 0 is a prograde disk, s a < 0 a retrograde one. Sweeping the spin through 0 then
// changes the disk smoothly (it turns retrograde); tying s to sign(a) flipped the whole
// disk at a = 0. A disk orbiting the other way is chosen with s.
// Used by the sheet's redshift below and by the gas's (DiskVolume.hlsl): one formula.
double KeplerOmegaKS(double r, double M, double a, double s)
{
    double sqM = SqrtKS(M);
    s = s < 0.0 ? -1.0 : 1.0;
    return s * sqM / (r * SqrtKS(r) + s * a * sqM);
}

// g = nu_obs/nu_emit between a prograde Keplerian gas element at equatorial radius
// rc and THE CAMERA:
//     g = (-p.u_cam) / (-p.u_gas) = 1 / ( u^t * E * (1 - Omega * lambda) )
//   lambda = L_z/E and E = -p_t are the traced ray's conserved quantities. The ray is
//   generated with unit energy in the camera's local frame (TetradKS), so -p.u_cam = 1
//   and E is what that unit local energy is worth at infinity: E < 1 for a camera
//   sitting in the potential well. Dropping E (as this function used to) assumes an
//   observer at infinity: ~2% low in g at 50 M but ~13% (65% in g^4 brightness) at 9 M.
//   The factors: u^t = gravitational redshift + transverse Doppler of the orbiting
//   gas; (1 - Omega lambda) = line-of-sight Doppler (the left/right asymmetry); 1/E =
//   the camera's own blueshift from sitting deep in the well.
double DiskRedshift(double M, double a, double lambda, double E, double rc, double dir)
{
    double Omega = KeplerOmegaKS(rc, M, a, dir);
    double gtt = -(1.0 - 2.0 * M / rc);
    double gtp = -2.0 * M * a / rc;
    double gpp = rc * rc + a * a + 2.0 * M * a * a / rc;
    double denom = -(gtt + 2.0 * Omega * gtp + Omega * Omega * gpp);
    if (denom <= 0.0) return 0.0;
    double ut = 1.0 / SqrtKS(denom);
    double d = (1.0 - Omega * lambda) * ut * E;
    if (d <= 1e-6) return 0.0;
    return 1.0 / d;
}

// Artistic exposure of actual long-path disk images. 1 preserves the source
// model; no light is added to captured rays, the sky, stars, or scene objects.
float PhotonRingGain(float sweep, float gain)
{
    return lerp(1.0, max(gain, 1.0), smoothstep(2.0 * 3.14159265, 3.0 * 3.14159265, sweep));
}

// Radial temperature shape T(r) / T_peak: zero-torque thin disk, 1 at r = (49/36) r_in.
float DiskTempShape(double rc, double rInner)
{
    float x = (float)(rInner / rc);                           // in (0,1]
    return pow(x, 0.75) * pow(max(1.0 - sqrt(x), 0.0), 0.25) / 0.488;
}

// HDR disk colour at a crossing.
//   * Radial law: the NEWTONIAN zero-torque thin-disk (Shakura-Sunyaev) shape
//       T(r) ~ r^-3/4 (1 - sqrt(r_in/r))^1/4
//     (not the relativistic Novikov-Thorne profile: no Kerr correction factors;
//     the r here is the Kerr-Schild crossing radius and r_in the inner edge)
//     which is ZERO at the inner edge (no torque there), peaks at r = (49/36) r_in
//     and then cools outward: white-hot just outside the inner edge, amber far out,
//     instead of "brightest at a hard inner rim".
//   * Observed temperature T_obs = g T; bolometric brightness ~ g^4 T^4, which is
//     genuinely HDR (the peak is a few x white, the approaching side several times
//     that): this is what gives the tone map a shoulder to roll into and lets bloom
//     and the lens flare engage.
//   * `density` (DiskPattern) modulates the emission so the streaks read as gas.
//   * `debugMode`: 0 = normal; 1 = false-colour map of g itself (blue = blueshift, red =
//     redshift, one stop of log2 g = full saturation), to SEE how much of the look is
//     relativity; 2 = relativity switched off in the shading (g = 1; lensing stays).
// colourBoost multiplies the temperature used for the HUE only (a scattering-diluted
// blackbody has a higher colour temperature than its gas: DiskVolume.hlsl); thermalScale
// multiplies the thermal radiance (the matching dilution). 1, 1 = plain blackbody.
float3 ShadeDiskGX(double gsh, double rc, double rInner,
                   float density, int debugMode, float4 look, float4 sunDirSize, float4 sunColor,
                   float colourBoost, float thermalScale)
{
    if (debugMode == 1)
    {
        float lg = clamp(log2(max((float) gsh, 1e-3)), -1.0, 1.0);
        float3 cold = float3(1.0, 0.12, 0.05), hot = float3(0.10, 0.35, 1.0);
        return lerp(float3(0.55, 0.55, 0.55), lg > 0.0 ? hot : cold, abs(lg)) * 0.8;
    }
    if (debugMode == 2) gsh = 1.0;
    float  shape = DiskTempShape(rc, rInner);                 // 1 at the peak
    float  Tlocal = look.x * shape;   // peak; ~2300 K (deep amber) at the outer edge, g-shifted per side
    float  Tobs   = (float) gsh * Tlocal;
    float  g4     = (float)(gsh * gsh * gsh * gsh);
    float  t4     = shape * shape * shape;   // a touch flatter than T^4 so the cool outer disk stays readable
    // Hot dense filaments over a dimmer inter-streak glow.
    float  gas    = 0.22 + 1.55 * density * sqrt(density);
    float3 emitted = BlackbodyRGB(max(Tobs * colourBoost, 800.0)) * (look.y * g4 * t4 * gas * thermalScale);

    // Sunlight scattered by the gas (nearby sun, SkyModel.hlsli::SkySun). The disc of
    // angular radius R and radiance L subtends pi R^2 sr, so the disk plane receives
    // irradiance E = L pi R^2 |cos(incidence)|, and a diffuse (Lambert) scatterer of
    // albedo A returns A E / pi = A L R^2 |n.l| toward every direction. Denser gas
    // scatters more. Both faces are lit (|n.l|): the disk is thin and the lensed
    // underside is visible too.
    // APPROXIMATIONS, deliberately: the incoming sunlight is not lensed or shadowed
    // by the hole (it arrives along the straight sun direction everywhere), and only
    // the outgoing leg's g^4 is applied - the infall blueshift and the gas's receding
    // /approaching motion relative to the sun are ignored.
    float3 scattered = float3(0.0, 0.0, 0.0);
    float  R = sunDirSize.w;
    if (R > 0.0 && debugMode == 0)
    {
        const float albedo = 0.35;
        scattered = sunColor.rgb * (albedo * R * R * abs(sunDirSize.z) * (0.25 + 0.75 * density) * g4);
    }
    return emitted + scattered;
}

float3 ShadeDiskG(double gsh, double rc, double rInner,
                  float density, int debugMode, float4 look, float4 sunDirSize, float4 sunColor)
{
    return ShadeDiskGX(gsh, rc, rInner, density, debugMode, look, sunDirSize, sunColor, 1.0, 1.0);
}

// Thin-sheet entry point: g from the ray's conserved lambda = L_z/E, valid for gas on a
// circular orbit IN THE EQUATORIAL PLANE. The volume (DiskVolume.hlsl) computes g point-wise
// instead and calls ShadeDiskG directly.
float3 ShadeDisk(double M, double a, double dir, double lambda, double E, double rc, double rInner,
                 float density, int debugMode, float4 look, float4 sunDirSize, float4 sunColor)
{
    return ShadeDiskG(DiskRedshift(M, a, lambda, E, rc, dir), rc, rInner, density, debugMode, look, sunDirSize, sunColor);
}

// Companion star surface: blackbody hue carried in starColor, solar limb darkening,
// and the gravitational redshift of a (nearly) static emitter at Kerr radius r seen
// by the camera: g = sqrt(1 - 2M/r) / E, brightness ~ g^4. A star can only exist well
// outside its tidal radius, where this is a few percent at most - but it is free.
float3 ShadeStar(double M, double E, double r, float mu, float3 starRadiance, float areaScale)
{
    float g    = (float)(SqrtKS(max(1.0 - 2.0 * M / max(r, 2.0 * M + 1e-3), 1e-4)) / max(E, 1e-6));
    float limb = 1.0 - 0.6 * (1.0 - saturate(mu));
    return starRadiance * (limb * g * g * g * g * areaScale);
}

#endif // BLACKHOLE_DISK_HLSL
