// BlackHole/WeakFieldAuto.hlsli - the automatic far-field threshold: the impact parameter beyond
// which the closed-form deflection (WeakField.hlsl, WeakFieldKerr.hlsli) is good to a given angle.
// Compiled as HLSL (WeakField.hlsl) and as C++ (Tests/TestRedshiftCull.cpp).

#ifndef BLACKHOLE_WEAK_FIELD_AUTO_HLSLI
#define BLACKHOLE_WEAK_FIELD_AUTO_HLSLI

#ifdef __cplusplus
#include <algorithm>
#include <cmath>
namespace bhr {
#define BHR_WF_FN inline
#else
#define BHR_WF_FN
#endif

// The model error of the far-field bending (WeakFieldKerr.hlsli), measured against the double
// precision CPU reference (Tests/TestWeakFieldKerr.cpp, docs/Physics.md), as an upper envelope over
// spin axis, side of the closest approach and observer distance, for |a| <= M:
//     E(b, r0) = |a/M| (2 f u^3 + 2000 u^5),   u = M / b,   f = 1 + 2 (b / r0)^2  (at most 3).
// The Schwarzschild part is exact; what remains is the spin at the order the fits do not
// reach. The exact part needs B >= 8 M (the turning point of the orbit exists).
BHR_WF_FN float WeakFieldModelError(float aOverM, float bOverM, float r0OverM)
{
#ifdef __cplusplus
    using std::abs;
    using std::max;
    using std::min;
#endif
    float u = 1.0f / max(bOverM, 1.0f);
    float q = bOverM / max(r0OverM, 1.0f);
    float f = min(1.0f + 2.0f * q * q, 3.0f);
    return abs(aOverM) * (2.0f * f * u * u * u + 2000.0f * u * u * u * u * u);
}

// The impact parameter (in M) beyond which E stays under `tolRad`, half of it for each term,
// never below minB or 8 M. r0OverM: the observer's distance from the hole.
BHR_WF_FN float WeakFieldAutoB(float aOverM, float tolRad, float minB, float r0OverM)
{
#ifdef __cplusplus
    using std::abs;
    using std::max;
    using std::min;
    using std::pow;
#endif
    float tol = max(tolRad, 1.0e-9f);
    float aa  = abs(aOverM);
    float r0  = max(r0OverM, 1.0f);
    float b3  = pow(4.0f * aa / tol, 1.0f / 3.0f);
    for (int i = 0; i < 2; ++i)
    {
        float f = min(1.0f + 2.0f * (b3 / r0) * (b3 / r0), 3.0f);
        b3      = pow(4.0f * f * aa / tol, 1.0f / 3.0f);
    }
    float b5 = pow(4000.0f * aa / tol, 0.2f);
    return max(max(minB, 8.0f), max(b3, b5));
}

#ifdef __cplusplus
} // namespace bhr
#endif
#undef BHR_WF_FN

#endif
