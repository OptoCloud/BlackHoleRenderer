// Progressive/Foveation.hlsli - how the ray density falls off away from the view centre (VR).
// Compiled as HLSL (GenerateSamples) and as C++ (Tests/TestFoveation.cpp).

#ifndef BHR_FOVEATION_HLSLI
#define BHR_FOVEATION_HLSLI

#ifdef __cplusplus
namespace bhr {
#define BHR_FOV_FN inline constexpr
#else
#define BHR_FOV_FN
#endif

// Factor on the ray density at angleDeg from the view axis: 1 out to innerDeg, then a smooth
// step down over widthDeg to edgeDensity, which holds from there on.
BHR_FOV_FN float FoveationFactor(float angleDeg, float innerDeg, float widthDeg, float edgeDensity)
{
    float t = (angleDeg - innerDeg) / (widthDeg > 1.0e-3f ? widthDeg : 1.0e-3f);
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    return 1.0f + (edgeDensity - 1.0f) * (t * t * (3.0f - 2.0f * t));
}

// The density a pixel is sampled with. The falloff alone never takes it below 1/32, which
// the preview's fill-in still covers without holes (Reconstruct reaches 16 pixels).
BHR_FOV_FN float FoveatedDensity(float density, float factor)
{
    float lowest = density < 0.03125f ? density : 0.03125f;
    float thinned = density * factor;
    return thinned > lowest ? thinned : lowest;
}

// The automatic far-field's error tolerance (radians) where the density is thinned by
// `factor`: looser off-centre, where the lenses are soft, and never more than 4 times the
// centre's (a quarter pixel there, so at most one pixel).
BHR_FOV_FN float FoveatedTolerance(float tolRad, float factor)
{
    return tolRad / (factor > 0.25f ? factor : 0.25f);
}

#ifdef __cplusplus
} // namespace bhr
#endif
#undef BHR_FOV_FN

#endif
