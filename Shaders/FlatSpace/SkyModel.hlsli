// FlatSpace/SkyModel.hlsli - the procedural galaxy sky, as ONE source compiled by
// BOTH DXC (SkyBackground.hlsl, the 16k GPU cubemap) and the host C++ compiler
// (Sky/SkyModel.h, used by the CPU cubemap, the star catalog's dust attenuation
// and the SkyPreview tool). A single body of code means the GPU sky, the CPU sky
// and the stars can never drift apart.
//
// DUAL-LANGUAGE RULES (break one and one of the two compilers rejects the file):
//   * pure ASCII
//   * every float literal carries an 'f' suffix (glm has no vec3 * double)
//   * no swizzles, no 'out' params, no asuint/asfloat - component access only
//   * functions are declared SKY_FN (empty for HLSL, 'inline' for C++)
//   * only intrinsics that exist in both HLSL and glm, plus the shims that
//     Sky/SkyModel.h supplies for C++: frac, lerp, saturate
//
// Everything is a function of a unit direction in WORLD space (Z up). All noise is
// 3D noise evaluated on the unit sphere, so there are no seams and no polar pinch
// (the previous sky used 2D noise over atan2/asin coordinates and had both).

#ifndef SKY_MODEL_HLSLI
#define SKY_MODEL_HLSLI

#ifndef SKY_FN
#define SKY_FN
#endif

// --------------------------------------------------------------------------
// Galactic frame. The pole is tilted ~25 deg off world-up so the band crosses the
// default view on a diagonal, and the galactic centre sits ~24 deg off the default
// view axis: the bulge is in frame beside the black hole and gets lensed around it.
// (pole, centre, east) is a right-handed orthonormal basis.
// --------------------------------------------------------------------------
SKY_FN float3 SkyPole()   { return float3( 0.119952f,  0.419832f, 0.899640f); }
SKY_FN float3 SkyCentre() { return float3(-0.906949f, -0.322237f, 0.271304f); }
SKY_FN float3 SkyEast()   { return float3( 0.403800f, -0.848472f, 0.342113f); }

// --------------------------------------------------------------------------
// Integer hashing + gradient noise. Integer ops are bit-identical on GPU and CPU,
// so the dust a star is dimmed by on the CPU is the dust the GPU painted.
// --------------------------------------------------------------------------
SKY_FN uint SkyHashU(uint x)
{
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

// Uniform [0,1) from an index + salt.
SKY_FN float SkyRand(int i, uint salt)
{
    uint h = SkyHashU(uint(i) * 747796405u + salt * 2891336453u + 1u);
    return float(h >> 8) * (1.0f / 16777216.0f);
}

SKY_FN float SkyGrad(int ix, int iy, int iz, float fx, float fy, float fz, uint seed)
{
    uint h = SkyHashU(uint(ix) * 0x8da6b343u ^ uint(iy) * 0xd8163841u ^ uint(iz) * 0xcb1ab31fu ^ seed);
    float gx = float(h & 1023u)         * (2.0f / 1023.0f) - 1.0f;
    float gy = float((h >> 10) & 1023u) * (2.0f / 1023.0f) - 1.0f;
    float gz = float((h >> 20) & 1023u) * (2.0f / 1023.0f) - 1.0f;
    return gx * fx + gy * fy + gz * fz;
}

// 3D gradient noise, quintic interpolation, roughly [-1,1].
SKY_FN float SkyNoise(float3 p, uint seed)
{
    float flx = floor(p.x), fly = floor(p.y), flz = floor(p.z);
    int   ix = int(flx), iy = int(fly), iz = int(flz);
    float fx = p.x - flx, fy = p.y - fly, fz = p.z - flz;
    float ux = fx * fx * fx * (fx * (fx * 6.0f - 15.0f) + 10.0f);
    float uy = fy * fy * fy * (fy * (fy * 6.0f - 15.0f) + 10.0f);
    float uz = fz * fz * fz * (fz * (fz * 6.0f - 15.0f) + 10.0f);

    float n000 = SkyGrad(ix,     iy,     iz,     fx,        fy,        fz,        seed);
    float n100 = SkyGrad(ix + 1, iy,     iz,     fx - 1.0f, fy,        fz,        seed);
    float n010 = SkyGrad(ix,     iy + 1, iz,     fx,        fy - 1.0f, fz,        seed);
    float n110 = SkyGrad(ix + 1, iy + 1, iz,     fx - 1.0f, fy - 1.0f, fz,        seed);
    float n001 = SkyGrad(ix,     iy,     iz + 1, fx,        fy,        fz - 1.0f, seed);
    float n101 = SkyGrad(ix + 1, iy,     iz + 1, fx - 1.0f, fy,        fz - 1.0f, seed);
    float n011 = SkyGrad(ix,     iy + 1, iz + 1, fx,        fy - 1.0f, fz - 1.0f, seed);
    float n111 = SkyGrad(ix + 1, iy + 1, iz + 1, fx - 1.0f, fy - 1.0f, fz - 1.0f, seed);

    float nx00 = lerp(n000, n100, ux), nx10 = lerp(n010, n110, ux);
    float nx01 = lerp(n001, n101, ux), nx11 = lerp(n011, n111, ux);
    return lerp(lerp(nx00, nx10, uy), lerp(nx01, nx11, uy), uz) * 1.6f;
}

// Fractal sum, roughly [-1,1].
SKY_FN float SkyFbm(float3 p, int octaves, uint seed)
{
    float v = 0.0f, a = 0.5f;
    for (int i = 0; i < octaves; i++)
    {
        v += a * SkyNoise(p, seed + uint(i) * 101u);
        p  = p * 2.03f + float3(17.1f, 9.2f, 3.7f);
        a *= 0.5f;
    }
    return v;
}

// Ridged fractal in [0,1]: sharp bright creases = filaments.
SKY_FN float SkyRidged(float3 p, int octaves, uint seed)
{
    float v = 0.0f, a = 0.5f, norm = 0.0f;
    for (int i = 0; i < octaves; i++)
    {
        float n = 1.0f - abs(SkyNoise(p, seed + uint(i) * 131u));
        v    += a * n * n;
        norm += a;
        p  = p * 2.07f + float3(5.3f, 21.7f, 11.9f);
        a *= 0.5f;
    }
    return v / norm;
}

// --------------------------------------------------------------------------
// Galactic coordinates of a direction.
//   sinB   : sin(galactic latitude), 0 in the plane
//   toward : 1 facing the galactic centre, 0 facing the anticentre
//   cx, cy : components along the centre / east axes
// Deliberately NO atan2 longitude: atan2(0,0) at the galactic poles is NaN on GPUs
// (it was fine on the CPU), and one NaN texel anywhere in the sky is fatal - rays
// near the photon ring see the WHOLE sky, and bloom then smears the NaN into big
// black rectangles in the middle of the frame.
// --------------------------------------------------------------------------
struct SkyGalactic
{
    float sinB;
    float toward;
    float cx;
    float cy;
};

SKY_FN SkyGalactic SkyToGalactic(float3 dir)
{
    SkyGalactic g;
    float cx = dot(dir, SkyCentre());
    float cy = dot(dir, SkyEast());
    g.sinB   = dot(dir, SkyPole());
    g.cx     = cx;
    g.cy     = cy;
    g.toward = 0.5f + 0.5f * cx / max(sqrt(cx * cx + cy * cy), 1.0e-5f);
    return g;
}

// --------------------------------------------------------------------------
// Interstellar dust: optical depth along a direction. Dust hugs the plane far more
// tightly than the stars do, and is filamentary - so the lanes (the Great Rift)
// cut dark channels through the middle of the bright band. The noise domain is
// stretched along the pole so features run long in longitude, thin in latitude.
// Shared by the diffuse glow and (on the CPU) by every catalog star.
// --------------------------------------------------------------------------
SKY_FN float SkyDustTau(float3 dir)
{
    SkyGalactic g = SkyToGalactic(dir);
    float lat = g.sinB / 0.26f;
    float env = exp(-lat * lat);                     // wide envelope: no dust off-plane
    if (env < 0.003f)
        return 0.0f;

    float3 q = dir + SkyPole() * (g.sinB * 1.1f);    // mild anisotropy: lanes favour the plane
    float3 w = float3(SkyFbm(q * 2.1f, 3, 11u), SkyFbm(q * 2.1f, 3, 23u), SkyFbm(q * 2.1f, 3, 37u));
    q = q + w * 0.10f;                               // a LITTLE warp; more reads as marbling

    // Billowy cloud complexes with filamentary fine structure, not ribbons: a
    // thresholded many-octave fbm gives patchy clouds with ragged edges, and the
    // ridged term only etches detail into them.
    float clouds = SkyFbm(q * 2.6f, 7, 71u);
    float fil    = SkyRidged(q * 9.0f, 4, 91u);
    float field  = clouds + 0.22f * (fil - 0.5f);
    float thin   = g.sinB / 0.095f;
    float rift   = exp(-thin * thin);                // the dense mid-plane sheet

    float tau = 2.2f * smoothstep(0.02f, 0.45f, field) * (0.12f + 0.88f * rift);
    return tau * env * (0.50f + 0.50f * g.toward);
}

// Wavelength-dependent transmission: blue is extinguished hardest, so whatever
// shines through dust is dimmed AND reddened (why lane edges glow amber).
SKY_FN float3 SkyDustTransmission(float tau)
{
    return float3(exp(-tau * 0.86f), exp(-tau * 1.0f), exp(-tau * 1.20f));
}

// --------------------------------------------------------------------------
// Unresolved starlight: thin disk + central bulge, modulated into star clouds.
// --------------------------------------------------------------------------
SKY_FN float3 SkyDiffuseGlow(float3 dir, SkyGalactic g)
{
    float t2 = g.toward * g.toward;
    // Disk: exponential in latitude; thicker and much brighter toward the centre.
    float hb   = lerp(0.060f, 0.125f, t2);
    float disk = exp(-abs(g.sinB) / hb) * lerp(0.30f, 1.0f, t2 * sqrt(g.toward));
    // A faint thick-disk skirt keeps the band from ending in a hard line.
    disk += 0.10f * exp(-abs(g.sinB) / 0.30f) * lerp(0.4f, 1.0f, g.toward);

    // Star clouds: large soft brightness variations along the band.
    float clouds = 0.45f + 1.10f * saturate(0.5f + SkyFbm(dir * 7.0f + float3(3.1f, 7.7f, 1.3f), 6, 5u));

    // Bulge: boxy ellipsoid around the centre with a tight bright core.
    // cy ~ sin(longitude) near the centre; the cx > 0 gate drops the mirror image
    // at the anticentre (where cy -> 0 again). At cx = 0 the term is already ~e^-8.
    float bl = g.cy / 0.33f;
    float bb = g.sinB / 0.19f;
    float br = bl * bl + bb * bb;
    float bulge = (g.cx > 0.0f) ? (exp(-br) + 0.9f * exp(-br * 7.0f)) : 0.0f;

    // Deliberately faint: this is only the light of stars BEYOND the procedural field's
    // mag-12 limit. The visible band is the star field itself (SkyStars), whose
    // unresolved bands supply their own mean brightness.
    float3 diskCol  = lerp(float3(0.62f, 0.74f, 1.00f), float3(0.96f, 0.90f, 0.82f), t2);
    float3 bulgeCol = float3(1.00f, 0.88f, 0.72f);
    return diskCol * (disk * clouds * 0.009f) + bulgeCol * (bulge * (0.55f + 0.45f * clouds) * 0.016f);
}

// --------------------------------------------------------------------------
// Emission nebulae: a handful of H-II regions scattered along the plane. Red
// H-alpha body, teal [O III] where the gas is densest, carved by warped noise.
// --------------------------------------------------------------------------
SKY_FN float3 SkyNebulae(float3 dir)
{
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    for (int i = 0; i < 9; i++)
    {
        float lon  = (SkyRand(i, 3u) * 2.0f - 1.0f) * 2.6f;
        float sb   = (SkyRand(i, 5u) * 2.0f - 1.0f) * 0.10f;
        float cb   = sqrt(1.0f - sb * sb);
        float3 c   = SkyCentre() * (cb * cos(lon)) + SkyEast() * (cb * sin(lon)) + SkyPole() * sb;
        float rad  = 0.045f + 0.11f * SkyRand(i, 7u);
        float cosd = dot(dir, c);
        if (cosd < cos(rad * 2.6f))
            continue;

        float3 d  = dir - c;                             // chord ~ angle for small radii
        float  r  = length(d) / rad;
        float3 lp = d * (5.5f / rad) + float3(float(i) * 13.7f, float(i) * 5.1f, float(i) * 9.3f);
        float3 wp = float3(SkyFbm(lp * 0.22f, 3, 301u), SkyFbm(lp * 0.22f, 3, 311u), SkyFbm(lp * 0.22f, 3, 321u));
        float  gas = SkyFbm(lp * 0.16f + wp * 1.4f, 5, 331u);
        float  fil = SkyRidged(lp * 0.30f + wp * 1.1f, 4, 341u);
        float  body = saturate(0.35f + gas) * exp(-r * r * 1.3f);
        float  dens = body * (0.35f + 0.65f * fil * fil);
        float  amp  = 0.035f + 0.075f * SkyRand(i, 9u);

        float3 ha   = float3(1.00f, 0.17f, 0.24f);
        float3 oiii = float3(0.18f, 0.78f, 0.74f);
        float  core = smoothstep(0.35f, 0.85f, dens);
        sum += (ha * dens + oiii * (core * dens * 0.8f)) * amp;
    }
    return sum;
}

// --------------------------------------------------------------------------
// Other galaxies: two irregular dwarf companions (Magellanic-cloud analogues)
// and a scatter of small distant ellipticals/spirals off the plane.
// --------------------------------------------------------------------------
SKY_FN float3 SkyGalaxies(float3 dir)
{
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    for (int i = 0; i < 14; i++)
    {
        // Uniform direction, pushed off the plane (they are hidden behind it).
        float  z   = SkyRand(i, 21u) * 2.0f - 1.0f;
        z = z * 0.75f + (z < 0.0f ? -0.25f : 0.25f);
        float  ph  = SkyRand(i, 23u) * 6.2831853f;
        float  rr  = sqrt(max(1.0f - z * z, 0.0f));
        float3 c   = SkyCentre() * (rr * cos(ph)) + SkyEast() * (rr * sin(ph)) + SkyPole() * z;
        bool   dwarf = i < 2;
        float  rad = dwarf ? (0.075f - 0.03f * float(i)) : (0.004f + 0.016f * SkyRand(i, 25u) * SkyRand(i, 27u));
        if (dot(dir, c) < cos(rad * 5.0f))
            continue;

        // Local tangent frame -> inclined elliptical profile.
        float3 t1 = normalize(cross(c, SkyPole() + float3(0.31f, 0.0f, 0.0f)));
        float3 t2 = cross(c, t1);
        float  pa = SkyRand(i, 29u) * 3.14159f;
        float3 d  = dir - c;
        float  x  = dot(d, t1) * cos(pa) + dot(d, t2) * sin(pa);
        float  y  = dot(d, t2) * cos(pa) - dot(d, t1) * sin(pa);
        float  q  = dwarf ? 0.7f : (0.25f + 0.7f * SkyRand(i, 31u));   // axis ratio
        float  r  = sqrt(x * x + (y / q) * (y / q)) / rad;

        if (dwarf)
        {
            float tex = saturate(0.55f + SkyFbm(d * (9.0f / rad) * 0.1f + float3(float(i) * 7.0f, 0.0f, 0.0f), 5, 401u));
            sum += float3(0.70f, 0.80f, 1.00f) * (exp(-r * r * 1.2f) * tex * 0.030f);
        }
        else
        {
            float prof = exp(-r * 1.7f) + 1.5f * exp(-r * r * 18.0f);   // disk + nucleus
            float amp  = 0.05f + 0.14f * SkyRand(i, 33u);
            sum += lerp(float3(1.0f, 0.86f, 0.70f), float3(0.75f, 0.84f, 1.0f), SkyRand(i, 35u)) * (prof * amp);
        }
    }
    return sum;
}

// --------------------------------------------------------------------------
// The whole star-free sky for one direction (linear RGB radiance). `tauOut`-style
// outputs are avoided (dual-language rule), so the dust depth is recomputed by the
// few callers that need it.
// --------------------------------------------------------------------------
SKY_FN float3 SkyBackgroundFromTau(float3 dir, float tau, float glowGain, float nebulaGain)
{
    SkyGalactic g = SkyToGalactic(dir);

    // Deep space is not flat black: a whisper of large-scale cirrus keeps the
    // empty regions from looking like a void fill.
    float  cirrus = saturate(0.5f + SkyFbm(dir * 1.7f + float3(40.0f, 12.0f, 7.0f), 4, 501u));
    float3 color  = float3(0.00055f, 0.00065f, 0.00100f) * (0.5f + 1.2f * cirrus);

    float3 T = SkyDustTransmission(tau);
    color += SkyDiffuseGlow(dir, g) * T * glowGain;
    color += SkyNebulae(dir) * lerp(float3(1.0f, 1.0f, 1.0f), T, 0.5f) * nebulaGain;   // half in front of the dust
    color += SkyGalaxies(dir) * T * nebulaGain;
    return color;
}

SKY_FN float3 SkyBackgroundColor(float3 dir)
{
    float3 color = SkyBackgroundFromTau(dir, SkyDustTau(dir), 1.0f, 1.0f);
    // min/max drop a NaN operand on GPUs: belt and braces (see SkyToGalactic).
    return min(max(color, float3(0.0f, 0.0f, 0.0f)), float3(1000.0f, 1000.0f, 1000.0f));
}

// ==========================================================================
// PROCEDURAL STAR FIELD - resolution independent.
//
// A texture can never hold the stars of a lensing renderer: near the Einstein ring
// the sky is magnified without bound, and a star is a POINT, not a texel. So stars
// are generated on demand from hashes and drawn analytically:
//
//   * The unit sphere sits inside a 3D lattice. Each lattice cell that the sphere's
//     surface shell passes through may hold one star at a hashed position, projected
//     radially onto the sphere. A 3D lattice has no seams, no poles, and its
//     neighbours are trivial (unlike cube-face or lat/long grids).
//   * One lattice per MAGNITUDE BAND (1.5 mag wide), with the cell sized so the
//     densest part of the galaxy has about one star per cell. Bright bands are
//     coarse and sparse; faint bands are fine and dense. ~6 million stars to
//     mag 12 exist implicitly; none are stored.
//   * A star is a point source of FLUX. It is drawn as a gaussian whose width is
//     the footprint the pixel sub-sample covers ON THE SKY, with peak = flux/area.
//     Consequences, all physical: stars never get blocky under magnification, a
//     lensing-magnified region (small sky footprint per pixel) shows correspondingly
//     BRIGHTER stars, and total light is conserved at every zoom.
//   * When the footprint grows past a band's cell size the band is unresolved: it
//     cross-fades into its own mean surface brightness (density * mean flux). This
//     is the star field's mip chain, and it is exact by construction - no popping,
//     no aliasing when the whole sky is squeezed into the photon ring.
//
// `footprint` is the angular RADIUS (radians) one sample covers on the sky.
// ==========================================================================

// Relative areal star density, mean ~1 over the sky: isotropic halo + thin disk
// (denser toward the centre) + bulge. `bandMix` 0 = nearby bright stars (isotropic),
// 1 = distant faint stars (fully confined to the galaxy).
SKY_FN float SkyStarDensity(SkyGalactic g, float bandMix)
{
    float t2   = g.toward * g.toward;
    float disk = exp(-abs(g.sinB) / 0.085f) * (0.22f + 0.78f * t2);
    float bl   = g.cy / 0.30f;
    float bb   = g.sinB / 0.16f;
    float bulge = (g.cx > 0.0f) ? exp(-(bl * bl + bb * bb)) : 0.0f;
    float galaxy = 0.22f + 4.2f * disk + 5.0f * bulge;
    return lerp(1.0f, galaxy, bandMix);
}
// Upper bound of SkyStarDensity (sizes the lattices so acceptance stays <= 1).
SKY_FN float SkyStarDensityMax() { return 0.22f + 4.2f + 5.0f; }

// Flux (radiance * steradian) of a star of apparent magnitude m. Same compressed
// 10^(-0.2 m) law and calibration as the baked catalog: a mag-0 star peaks near 5
// on a 1080p/60deg pixel.
SKY_FN float SkyStarFlux(float m)
{
    return 3.0e-6f * exp(-0.460517f * m);           // 10^(-0.2 m)
}

// Star colour from a hashed value: the magnitude-limited mix of blue-white A/B
// stars, white F/G, and amber K giants. Roughly unit luminance.
SKY_FN float3 SkyStarColor(float h)
{
    float3 hot  = float3(0.72f, 0.82f, 1.25f);
    float3 sun  = float3(1.00f, 0.98f, 0.92f);
    float3 cool = float3(1.35f, 0.85f, 0.50f);
    return (h < 0.45f) ? lerp(hot, sun, h / 0.45f) : lerp(sun, cool, (h - 0.45f) / 0.55f);
}

// --------------------------------------------------------------------------
// Landmark stars: the handful of NEARBY brilliant stars (a Sirius, a Polaris, an
// Arcturus) that any real sky has. Tens of light years away, so unlike the field
// they are isotropic (not tied to the galactic plane), essentially unreddened (in
// front of the dust), and few: 18 over the whole sphere, so a typical 60 degree
// frame holds about one and many frames hold none.
//
// They are deliberately NOT on the field's compressed 10^(-0.2 m) brightness law:
// that law exists to keep the faint carpet visible and leaves a mag -1 star only
// ~10x a mag 4 one. These get 10..60x the flux of a field mag-0 star, which at a
// 1080p footprint is a peak of several hundred - truly HDR, so bloom and the lens
// flare engage on them - plus a wide faint halo so they read as brilliant even with
// post off. Same point-source treatment as the field (flux / footprint area), so
// lensing magnification brightens them and they never go blocky.
// --------------------------------------------------------------------------
SKY_FN float3 SkyLandmarkStars(float3 dir, float footprint)
{
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    float sigma  = max(0.5f * footprint, 1.0e-6f);
    float inv2s2 = 1.0f / (2.0f * sigma * sigma);
    float peakK  = 1.0f / (6.2831853f * sigma * sigma);
    const float haloR = 2.2e-3f;                           // halo core radius (radians)
    for (int i = 0; i < 18; i++)                          // kSkyLandmarks: ~1 per 60 degree frame
    {
        float  z  = SkyRand(i, 101u) * 2.0f - 1.0f;        // uniform on the sphere
        float  ph = SkyRand(i, 103u) * 6.2831853f;
        float  rr = sqrt(max(1.0f - z * z, 0.0f));
        float3 sd = float3(rr * cos(ph), rr * sin(ph), z);
        float3 dd = dir - sd;
        float  d2 = dot(dd, dd);
        if (d2 > 4.0e-3f)                                  // > ~3.6 deg away: nothing to add
            continue;

        // Spectral class: nearby brilliant stars are mostly hot A/B dwarfs and giants,
        // with some F/G (Polaris, Capella) and a few orange/red giants (Arcturus, Betelgeuse).
        float  cls = SkyRand(i, 107u);
        float3 col = (cls < 0.40f) ? float3(0.62f, 0.78f, 1.35f)
                   : (cls < 0.62f) ? float3(1.00f, 1.00f, 1.00f)
                   : (cls < 0.84f) ? float3(1.12f, 1.00f, 0.78f)
                   :                 float3(1.45f, 0.78f, 0.38f);
        float  bright = 10.0f + 50.0f * SkyRand(i, 109u) * SkyRand(i, 113u);   // skewed: few at the top
        float  flux   = 3.0e-6f * bright;

        float core = (d2 * inv2s2 < 12.0f) ? peakK * exp(-d2 * inv2s2) : 0.0f;
        // Halo: a Lorentzian skirt carrying ~ the star's flux again, clipped by the
        // 3.6 deg early-out above (where it is already < 1e-3 of its peak).
        float halo = 0.35f / (3.14159265f * haloR * haloR) / ((1.0f + d2 / (haloR * haloR)) * (1.0f + d2 / (haloR * haloR)));
        sum += col * (flux * (core + halo));
    }
    return sum;
}

SKY_FN float3 SkyStars(float3 dir, float footprint, float tau)
{
    SkyGalactic g = SkyToGalactic(dir);
    float3 sum = float3(0.0f, 0.0f, 0.0f);

    // N(<m) = 5000 * 10^(0.51 (m - 6)): ~5000 naked-eye stars, the observed slope.
    const float kSlope = 0.51f * 2.302585f;         // ln(10) * 0.51
    const float magLo  = -1.5f;
    const float band   = 1.5f;
    const float rho    = SkyStarDensityMax();

    for (int L = 0; L < 9; L++)
    {
        float m0 = magLo + band * float(L);
        float m1 = m0 + band;
        float count = 5000.0f * (exp(kSlope * (m1 - 6.0f)) - exp(kSlope * (m0 - 6.0f)));
        float meanDensity = count / 12.566371f;                       // stars / sr
        float bandMix = saturate(float(L) / 5.0f);
        float density = meanDensity * SkyStarDensity(g, bandMix);     // here
        float cell    = 1.0f / sqrt(meanDensity * lerp(1.0f, rho, bandMix));   // ~1 star/cell at the peak

        // Dust: faint (distant) bands sit behind the whole column, bright ones in front.
        float  depth = saturate((m0 + 0.75f - 2.0f) / 6.0f);
        float3 T     = SkyDustTransmission(tau * depth);

        // Resolved fraction: 1 while the footprint is well inside a cell, 0 once it
        // spans several. The remainder is the band's mean surface brightness.
        float resolved = 1.0f - smoothstep(0.15f, 0.30f, footprint / cell);
        float meanFlux = SkyStarFlux(m0 + 0.62f * band);
        sum += SkyStarColor(0.5f) * T * (density * meanFlux * (1.0f - resolved));
        if (resolved <= 0.0f)
            continue;

        // The 2x2x2 lattice cells nearest the sample point reach >= 0.5 cell in every
        // direction, so a star's gaussian must die within that: 3 sigma <= 0.48 cell.
        // This is a HARD requirement - when it was violated (fade ending at 0.45 cell,
        // i.e. 3 sigma = 0.675 cell) the clipped tails left a faint dark grid along the
        // lattice planes, seen on screen as horizontal lines wherever a lattice axis
        // lines up with the view. The cap keeps flux (the peak rises as sigma shrinks).
        float sigma   = clamp(0.5f * footprint, 1.0e-6f, 0.16f * cell);
        float inv2s2  = 1.0f / (2.0f * sigma * sigma);
        float peakK   = 1.0f / (6.2831853f * sigma * sigma);
        float3 P      = dir / cell - float3(0.5f, 0.5f, 0.5f);
        float bx = floor(P.x), by = floor(P.y), bz = floor(P.z);
        float accept  = density * cell * cell;                         // <= ~1
        for (int c = 0; c < 8; c++)
        {
            int ix = int(bx) + (c & 1);
            int iy = int(by) + ((c >> 1) & 1);
            int iz = int(bz) + ((c >> 2) & 1);
            uint h = SkyHashU(uint(ix) * 0x8da6b343u ^ uint(iy) * 0xd8163841u ^ uint(iz) * 0xcb1ab31fu
                              ^ (uint(L) * 0x9e3779b9u + 0x51ed270bu));
            uint h2 = SkyHashU(h ^ 0x68bc21ebu);
            float3 q = float3((float(ix) + float(h & 1023u) / 1024.0f) * cell,
                              (float(iy) + float((h >> 10) & 1023u) / 1024.0f) * cell,
                              (float(iz) + float((h >> 20) & 1023u) / 1024.0f) * cell);
            // Only cells whose point lands in the unit shell of thickness `cell`
            // carry a star: that turns a volume density into the areal density.
            float ql = length(q);
            if (abs(ql - 1.0f) > 0.5f * cell)
                continue;
            if (float(h2 & 0xffffu) / 65536.0f >= accept)
                continue;

            float3 sd = q / ql;
            float3 dd = dir - sd;
            float  d2 = dot(dd, dd);
            if (d2 * inv2s2 > 9.0f)
                continue;

            float m = m0 + band * float((h2 >> 16) & 0xffu) / 256.0f;
            float3 col = SkyStarColor(float((h2 >> 24) & 0xffu) / 255.0f);
            sum += col * T * (SkyStarFlux(m) * peakK * exp(-d2 * inv2s2) * resolved);
        }
    }
    return sum + SkyLandmarkStars(dir, footprint);
}

// --------------------------------------------------------------------------
// THE SKY: everything, for one direction, band-limited to `footprint` (the angular
// radius in radians this sample covers on the sky). This is the single entry point
// for the transport shaders (procedural mode), the cubemap bake (texture mode, with
// footprint = the texel's radius) and the CPU preview.
// --------------------------------------------------------------------------
// --------------------------------------------------------------------------
// A nearby sun: an EXTENDED source (a disc of finite angular radius), not a point.
//   sunDirSize = (unit direction xyz, angular radius in radians); radius <= 0 = off
//   sunColor   = (linear RGB radiance of the disc centre, unused)
// The distinction matters under lensing. A point star carries FLUX, so magnification
// brightens it. A resolved disc carries SURFACE BRIGHTNESS, which lensing conserves
// (Liouville): near the hole the sun is stretched into arcs and Einstein rings of the
// SAME brightness, just bigger. So this term is a plain radiance lookup, antialiased
// over the sample footprint, with no 1/area factor.
//   Limb darkening: I(mu)/I(1) = 1 - u (1 - mu), u = 0.6 (solar, visible light).
//   Corona: a faint skirt out to a few radii so the limb does not end in a razor edge.
// --------------------------------------------------------------------------
SKY_FN float3 SkySun(float3 dir, float footprint, float4 sunDirSize, float4 sunColor)
{
    float R = sunDirSize.w;
    if (R <= 0.0f)
        return float3(0.0f, 0.0f, 0.0f);
    float3 sd = float3(sunDirSize.x, sunDirSize.y, sunDirSize.z);
    float3 dd = dir - sd;
    float  chord = sqrt(dot(dd, dd));
    if (chord > 8.0f * R)                                     // corona window ends at 8 R (below)
        return float3(0.0f, 0.0f, 0.0f);
    float theta = 2.0f * asin(min(0.5f * chord, 1.0f));      // exact angle from the chord
    float q     = theta / R;

    float edge  = saturate((R - theta) / max(footprint, 1.0e-6f) + 0.5f);   // footprint-wide AA
    float mu    = sqrt(max(1.0f - min(q, 1.0f) * min(q, 1.0f), 0.0f));
    float limb  = 1.0f - 0.6f * (1.0f - mu);
    // Windowed to reach exactly zero at the 8 R early-out above. Cutting a power law
    // off at a fixed radius left a visible hard-edged grey disc around the sun: at
    // radiance ~600 even 1e-5 of it shows against a black sky.
    float win    = saturate(1.0f - q / 7.5f);
    float corona = 0.004f * win * win / ((1.0f + q * q) * sqrt(1.0f + q * q));
    float3 col = float3(sunColor.x, sunColor.y, sunColor.z);
    return col * (edge * limb + corona);
}

// look = (star gain, glow gain, dust optical-depth gain, nebula/galaxy gain); all 1 = as designed.
SKY_FN float3 SkyColorFull(float3 dir, float footprint, float4 look, float4 sunDirSize, float4 sunColor)
{
    float  tau   = SkyDustTau(dir) * look.z;
    float3 color = SkyBackgroundFromTau(dir, tau, look.y, look.w) + SkyStars(dir, footprint, tau) * look.x;
    color += SkySun(dir, footprint, sunDirSize, sunColor);   // in front of everything: it is nearby
    return min(max(color, float3(0.0f, 0.0f, 0.0f)), float3(60000.0f, 60000.0f, 60000.0f));
}

SKY_FN float3 SkyColorLook(float3 dir, float footprint, float4 look)
{
    return SkyColorFull(dir, footprint, look, float4(0.0f, 0.0f, 1.0f, 0.0f), float4(0.0f, 0.0f, 0.0f, 0.0f));
}

SKY_FN float3 SkyColor(float3 dir, float footprint)
{
    return SkyColorLook(dir, footprint, float4(1.0f, 1.0f, 1.0f, 1.0f));
}

#endif // SKY_MODEL_HLSLI
