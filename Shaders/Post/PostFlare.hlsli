// Post/PostFlare.hlsli - the lens flare per pixel (host-precomputed PSF and ghost table,
// per-frame emitters) and the lens-bloom switches.
// Part of the shared post-process source (PostShared.hlsli includes every part), compiled
// by C++ and DXC; rules in PostCompat.hlsli. Pure ASCII.

#ifndef POST_FLARE_HLSLI
#define POST_FLARE_HLSLI

#include "Post/PostBloom.hlsli"

// --------------------------------------------------------------------------
// Lens flare per-pixel evaluation (host-precomputed PSF + ghost table, per-frame emitters).
// --------------------------------------------------------------------------

// Normalized iris radial coordinate: 0 at the center, 1 on the iris edge, >1 outside.
PP_FN float ApertureCoord(float2 p, float radius, int blades, float rot, float roundness, float curvature)
{
    if (radius <= 1e-6f) return 1e9f;
    float r    = plength(p);
    float edge = radius;
    if (blades >= 3)
    {
        const float seg  = 6.28318530718f / float(blades);
        const float half_ = pcos(0.5f * seg);                // apothem / circumradius
        float       ang  = patan2(p.y, p.x) - rot;
        float       a    = ang - seg * pfloor(ang / seg + 0.5f); // [-seg/2, seg/2]
        float       ca   = pcos(a);
        float       polyR = (ca > 1e-4f) ? (half_ / ca) * radius : radius;
        polyR += pclamp(curvature, 0.0f, 1.0f) * (radius - polyR);   // bulge blades
        edge   = plerp(polyR, radius, pclamp(roundness, 0.0f, 1.0f));
    }
    return r / edge;
}

PP_FN float ApertureMask(float2 p, float radius, int blades, float rot, float roundness, float curvature)
{
    float q = ApertureCoord(p, radius, blades, rot, roundness, curvature);
    return pclamp((1.0f - q) / 0.06f, 0.0f, 1.0f);
}

// Radial brightness profile of one ghost at iris coordinate q.
PP_FN float GhostProfile(float q, float softness, float ring)
{
    if (q >= 1.0f) return 0.0f;
    float soft = pclamp(softness, 0.02f, 0.95f);
    float t    = pclamp((1.0f - q) / soft, 0.0f, 1.0f);
    float edge = t * t * (3.0f - 2.0f * t);
    float rim  = pexp(-(q - 0.90f) * (q - 0.90f) * 160.0f);
    float fill = plerp(1.0f, 0.30f + 0.55f * q * q + 1.6f * rim, pclamp(ring, 0.0f, 1.0f));
    return edge * fill;
}

PP_FN bool LensBloomActive(PP_IN(PostParams) s)
{
    return s.bloomEnable != 0u && s.bloomMode == kBloomLens;
}

PP_FN float BloomMix(PP_IN(PostParams) s)
{
    return LensBloomActive(s) ? 1.0f : s.bloomIntensity;
}

// Bilinear sample of the square RGB diffraction PSF; black outside [0,1].
PP_FN float3 SamplePsf(PostImg psf, int dim, float2 uv)
{
    if (uv.x < 0.0f || uv.x > 1.0f || uv.y < 0.0f || uv.y > 1.0f)
        return F3(0.0f);
    return BloomBilinear(psf, dim, dim, uv * float(dim) - 0.5f, 1.0f);
}

// One flare-buffer texel: diffraction starburst, anamorphic streak and point ghosts summed
// over the emitters.
PP_FN float3 FlareRenderPixel(float2 uv, float aspect, PostImg psf, int psfDim, uint hasPsf,
                              PP_BUF(FlareEmitter) emitters, int numEmitters,
                              PP_BUF(FlareGhost) ghosts, int numGhosts, PP_IN(PostParams) s)
{
    const float2 center = F2(0.5f);
    float3 result = F3(0.0f);

    float psfToRadiance = 0.0f;
    if (s.diffractionEnable != 0u && hasPsf != 0u && s.diffractionScale > 1e-4f && !LensBloomActive(s))
    {
        float texel   = 2.0f * s.diffractionScale / float(psfDim);
        psfToRadiance = kFlareDiffractionGain * s.diffractionStrength
                      / (kFlarePsfStoreScale * texel * texel);
    }

    for (int e = 0; e < numEmitters; ++e)
    {
        const FlareEmitter em = emitters[e];

        float2 d = uv - em.uv;
        d.x *= aspect;

        if (psfToRadiance > 0.0f)
        {
            float2 puv = d / (2.0f * s.diffractionScale) + center;
            result += em.color * SamplePsf(psf, psfDim, puv) * psfToRadiance;
        }

        if (s.anamorphicStreak > 0.0f)
        {
            const float w    = 0.0035f + em.radius * 0.5f;
            const float len  = s.streakLength > 1e-3f ? s.streakLength : 1e-3f;
            float       ax   = d.x / len;
            float       ay   = d.y / w;
            float       fall = 1.0f / (1.0f + 24.0f * ax * ax);
            float       lineW = pexp(-ay * ay);
            float       k    = s.anamorphicStreak * kFlareStreakGain / (w * len);
            result += em.color * float3(0.30f, 0.55f, 1.0f) * (k * fall * lineW);
        }

        if (s.ghostsEnable != 0u && s.ghostSource == kGhostPoints)
        {
            float2 axis = center - em.uv;
            axis.x *= aspect;
            float off  = plength(axis);
            float tv   = pclamp((1.7f - off) / 1.3f, 0.0f, 1.0f);
            float vign = tv * tv * (3.0f - 2.0f * tv);
            if (vign <= 0.0f) continue;

            for (int g = 0; g < numGhosts; ++g)
            {
                const FlareGhost gh = ghosts[g];
                float  rEff = psqrt(gh.radius * gh.radius + em.radius * em.radius);
                float2 p    = d - axis * gh.axial;
                float  rMax = rEff * (1.0f + gh.chroma) * 1.02f;
                if (pdot(p, p) > rMax * rMax) continue;

                float q    = ApertureCoord(p, rEff, s.apertureBlades, s.apertureRotation,
                                           s.apertureRoundness, s.apertureCurvature);
                float soft = pclamp(gh.softness + em.radius / rEff, 0.0f, 0.95f);
                float3 prof = float3(GhostProfile(q / (1.0f + gh.chroma), soft, gh.ring),
                                     GhostProfile(q,                       soft, gh.ring),
                                     GhostProfile(q / (1.0f - gh.chroma), soft, gh.ring));
                float k = gh.intensity * s.ghostStrength * kFlareGhostGain * vign
                        / (3.14159265f * rEff * rEff);
                result += em.color * gh.tint * prof * k;
            }
        }
    }
    return result;
}

// Bilinear sample of the half-res flare buffer at a full-frame pixel.
PP_FN float3 FlareSample(PostImg flareBuf, int fw, int fh, int px, int py, int fullW, int fullH)
{
    float2 fc = (float2(float(px), float(py)) + 0.5f) * float2(float(fw), float(fh))
              / float2(float(fullW), float(fullH)) - 0.5f;
    return BloomBilinear(flareBuf, fw, fh, fc, 1.0f);
}

#endif // POST_FLARE_HLSLI
