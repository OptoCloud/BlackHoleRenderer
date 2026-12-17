// BlackHole/WeakFieldAuto.hlsli - the automatic far-field threshold: the impact parameter beyond
// which the closed-form deflection (WeakField.hlsl) is good to a given angle.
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

// The impact parameter (in M) beyond which the series is good to `tolRad`: the
// terms it leaves out are the spin's cubic cross term (about 10 pi |a|/M u^3, measured
// against the integrator at a finite camera distance: 10 to 32 |a| u^3) and the 4th
// order (3465 pi/64 u^4 ~ 170 u^4), each with 1.5x headroom. Never below minB.
BHR_WF_FN float WeakFieldAutoB(float aOverM, float tolRad, float minB)
{
#ifdef __cplusplus
    using std::abs;
    using std::max;
    using std::pow;
#endif
    float tol    = max(tolRad, 1.0e-9f);
    float bSpin  = pow(15.0f * 3.14159265f * abs(aOverM) / tol, 1.0f / 3.0f);
    float bOrder = pow(255.0f / tol, 0.25f);
    return max(minB, max(bSpin, bOrder));
}

#ifdef __cplusplus
} // namespace bhr
#endif
#undef BHR_WF_FN

#endif
