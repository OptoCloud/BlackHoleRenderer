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
//     A ray walks each band's cells (3D DDA) out to `reach` cells: individually drawn
//     stars, with parallax, at their true distance and brightness.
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

static const float kSfL[SF_BANDS] = {1.6e-3, 6.4e-3, 0.025, 0.1, 0.4, 1.6, 6.4, 25.0, 100.0, 400.0,
                                     1600.0, 6400.0, 25600.0, 1.0e5};
static const float kSfN[SF_BANDS] = {0.02, 0.02, 0.015, 0.008, 0.004, 0.002, 6e-4, 1.5e-4, 6e-5, 1.5e-5,
                                     3e-6, 5e-7, 1e-7, 3e-8};
static const float kSfT[SF_BANDS] = {2900.0, 3100.0, 3400.0, 3800.0, 4700.0, 6000.0, 7500.0, 9500.0,
                                     12000.0, 15000.0, 19000.0, 24000.0, 30000.0, 35000.0};
static const float kSfGiant[SF_BANDS] = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.3, 0.6, 0.5, 0.3, 0.3, 0.3, 0.3};
static const float kSfGiantT[SF_BANDS] = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 4800.0, 4500.0, 4200.0,
                                          4000.0, 3800.0, 3600.0, 3500.0};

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
// params1 = (dust gain, glow gain, reach in cells, unused)
// originPc = the observer's position in the field (pc); dir = the ray's direction at infinity.
// (Camera motion around the hole is ~1e-5 pc for a Sgr A*-sized hole: no visible parallax,
// so the hole's own position stands in for the camera's.)
float3 StarfieldSky(float3 originPc, float3 dir, float footprint, float4 params0, float4 params1, float4 nearStars)
{
    float  gain   = params0.y;
    uint   seed   = (uint) params0.z;
    float  cells  = max(params1.z, 1.0);
    float3 o      = originPc;
    float  sigma  = max(SF_PSF * footprint, 1e-9);
    float  coneTan = tan(min(5.0 * sigma + 0.01, 1.5));   // the cone a star can be drawn in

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

    [loop] for (int k = 0; k < SF_BANDS; ++k)
    {
        float n     = kSfN[k];
        float C     = pow(0.5 / n, 1.0 / 3.0);             // pc, ~half a star per cell here
        float reach = cells * C;
        float Lk    = kSfL[k];
        float T0    = kSfT[k];
        float Rk    = SfRadiusPc(Lk, T0);
        float3 Jk   = SfDiscRadiance(T0) * (0.8 * 3.14159265 * Rk * Rk * 1.08);   // mean over the band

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
            float w = smoothstep(0.6 * reach, reach, dmid[i]);
            glow    += gdd[i] * w * ext[i];
            cnt[i]   = gdd[i] * w * dmid[i] * dmid[i];
            count   += cnt[i];
        }
        float  Nsr     = n * count;                       // far stars per steradian here
        float  latCell = SF_LATTICE;                      // radians
        float  accept  = min(Nsr * latCell * latCell, 1.0);
        float  resolved = 1.0 - smoothstep(0.15, 0.30, footprint / latCell);
        float  drawn   = Nsr > 0.0 ? accept / (Nsr * latCell * latCell) : 0.0;   // share drawn as points
        sum += Jk * n * glow * (1.0 - resolved * drawn) * params1.y;
        if (resolved > 0.0 && accept > 0.0)
        {
            // Direction lattice (as SkyModel.hlsli SkyStars): cells of side latCell on a
            // 3D grid; a cell carries a star when its hashed point lands in the unit shell.
            // 3 sigma of the point spread stays inside half a cell (no clipped tails).
            float  fsig  = clamp(SF_PSF * footprint, 1.0e-7, 0.16 * latCell);
            float  inv2s = 1.0 / (2.0 * fsig * fsig);
            float  peak  = 1.0 / (6.2831853 * fsig * fsig);
            float3 P     = dir / latCell - 0.5;
            float3 b     = floor(P);
            uint   fsalt = seed * 0x2c1b3c6du + uint(k) * 0x297a2d39u + 0x7f4a7c15u;
            [loop] for (int c = 0; c < 8; ++c)
            {
                int ix = int(b.x) + (c & 1), iy = int(b.y) + ((c >> 1) & 1), iz = int(b.z) + ((c >> 2) & 1);
                uint h  = SkyHashU(uint(ix) * 0x8da6b343u ^ uint(iy) * 0xd8163841u ^ uint(iz) * 0xcb1ab31fu ^ fsalt);
                uint h2 = SkyHashU(h ^ 0x68bc21ebu);
                float3 q = (float3(ix, iy, iz) + float3(float(h & 1023u), float((h >> 10) & 1023u),
                                                        float((h >> 20) & 1023u)) / 1024.0) * latCell;
                float ql = length(q);
                if (abs(ql - 1.0) > 0.5 * latCell) continue;
                if (float(h2 & 0xffffu) / 65536.0 >= accept) continue;
                float3 dd = dir - q / ql;
                float  d2 = dot(dd, dd);
                if (d2 * inv2s > 9.0) continue;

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
                sum += SfDiscRadiance(T) * ext[j] * (flux * peak * exp(-d2 * inv2s) * resolved * params1.y);
            }
        }

        // Individual stars: walk the band's grid.
        float3 p    = o / C;
        int3   cell = int3(floor(p));
        int3   stp  = int3(dir.x >= 0.0 ? 1 : -1, dir.y >= 0.0 ? 1 : -1, dir.z >= 0.0 ? 1 : -1);
        float3 inv  = float3(abs(dir.x) > 1e-12 ? 1.0 / dir.x : 1e30,
                             abs(dir.y) > 1e-12 ? 1.0 / dir.y : 1e30,
                             abs(dir.z) > 1e-12 ? 1.0 / dir.z : 1e30);
        float3 tMax = (float3(cell) + float3(stp > 0) - p) * inv * C;
        float3 tDel = abs(inv) * C;
        uint   salt = seed * 0x9e3779b9u + uint(k) * 0x85ebca6bu;
        // Through a ball of `reach` cells a ray crosses at most ~3 x reach cells (+2 slack).
        int steps = min(int(3.0 * cells) + 2, 26);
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

                    if (angR > sigma)
                    {
                        float edge = saturate((angR - theta) / (2.0 * sigma) + 0.5);
                        float qq   = min(theta / angR, 1.0);
                        float mu   = sqrt(max(1.0 - qq * qq, 0.0));
                        sum = lerp(sum, B * (1.0 - 0.6 * (1.0 - mu)), edge);   // opaque disc
                    }
                    else
                    {
                        float flux = 0.8 * 3.14159265 * angR * angR;
                        sum += B * (flux * exp(-0.5 * theta * theta / (sigma * sigma)) / (6.2831853 * sigma * sigma));
                    }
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
        float  pad   = min(5.0 * sigma + 0.001, 0.03);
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
                float3 v = A.xyz;
                float  t = dot(v, dir);
                if (t <= 0.0) continue;
                float  d = length(v);
                float  theta = atan2(length(v - t * dir), t);
                float  Tk = vk::RawBufferLoad<float>(starBase + uint64_t(si) * 32ull + 16ull, 4);
                float  R  = SfRadiusPc(A.w, Tk);
                float  angR = R / d;
                if (theta > 5.0 * sigma + angR) continue;

                float fi  = clamp(log(max(d, SF_D0) / SF_D0) / logRatio, 0.0, float(SF_MARCH));
                int   i0  = min(int(fi), SF_MARCH - 1);
                float tau = lerp(tauV[i0], tauV[i0 + 1], fi - float(i0));
                float3 B  = SfDiscRadiance(Tk) * exp(-tau * float3(0.75, 1.0, 1.32));

                if (angR > sigma)
                {
                    float edge = saturate((angR - theta) / (2.0 * sigma) + 0.5);
                    float qq   = min(theta / angR, 1.0);
                    float mu   = sqrt(max(1.0 - qq * qq, 0.0));
                    sum = lerp(sum, B * (1.0 - 0.6 * (1.0 - mu)), edge);
                }
                else
                {
                    float flux = 0.8 * 3.14159265 * angR * angR;
                    sum += B * (flux * exp(-0.5 * theta * theta / (sigma * sigma)) / (6.2831853 * sigma * sigma));
                }
            }
        }
    }
    return sum * gain;
}

#endif // FLATSPACE_STARFIELD_HLSLI
