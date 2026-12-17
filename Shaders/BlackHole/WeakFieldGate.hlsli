// BlackHole/WeakFieldGate.hlsli - which rays the far-field shortcut (WeakField.hlsl) may bend in
// closed form. Compiled as HLSL (WeakField.hlsl) and as C++ (Tests/TestWeakFieldGate.cpp,
// namespace bhr::wfk). Include WeakFieldKerr.hlsli first. Pure ASCII, scalar float math.
//
// Two different numbers describe a ray leaving x0 along the coordinate velocity d (angle T from the
// direction to the hole):
//   - the straight-line closest approach, r0 sin T for a ray heading in and r0 itself for a ray
//     heading out. It says where the ray goes: everything it could hit must lie inside it (reach).
//   - the conserved impact parameter of its orbit, B = r0 sin T / sqrt(1 - 2 M sin^2 T / r0).
//     WeakFieldBendKerr evaluates the exact Schwarzschild orbit through its turning point s_m, the
//     root of P(s) = 1 - s^2 + 2 (M / B) s^3, and is good to float only for B >= 8 M. Below
//     sqrt(27) M that root does not exist at all and the result is garbage or NaN.
// For a ray heading in, B >= r0 sin T, so the first number bounds the second. For a ray heading
// out the first is r0, which says nothing about B: a camera looking away from the hole sends rays
// with any B from 0 up, and every one of them in the cone sin T < 8 M / r0 must be traced. With
// spin, WeakFieldBendKerr also evaluates the exact orbit about the lens shifted by 4/3 a z x d, so
// that lens's B is tested as well.

#ifndef BLACKHOLE_WEAK_FIELD_GATE_HLSLI
#define BLACKHOLE_WEAK_FIELD_GATE_HLSLI

#ifdef __cplusplus
#include <bit>
#include <cstdint>
namespace bhr::wfk {
#define BHR_WFG_FN inline
#define BHR_WFG_CONST inline constexpr
#else
#define BHR_WFG_FN
#define BHR_WFG_CONST static const
#endif

// The smallest impact parameter (in M) the closed form is exact for.
BHR_WFG_CONST float kWfMinB = 8.0f;

// The conserved impact parameter L / E of a ray at distance r0 and angle T from the hole; 0 when
// the expression has no meaning (r0 <= 2 M sin^2 T, inside the horizon).
BHR_WFG_FN float WfImpactB(float M, float r0, float sinT)
{
    float den = 1.0f - 2.0f * M / r0 * sinT * sinT;
    return den > 0.0f ? r0 * sinT / sqrt(den) : 0.0f;
}

// True for a finite float. A bit test, so no compiler or driver that assumes finite math can fold it.
BHR_WFG_FN bool WfFinite(float x)
{
#ifdef __cplusplus
    return (std::bit_cast<std::uint32_t>(x) & 0x7f800000u) != 0x7f800000u;
#else
    return (asuint(x) & 0x7f800000u) != 0x7f800000u;
#endif
}

// The gate: the ray and its start stay beyond `reach`, and the orbits WeakFieldBendKerr evaluates
// have B >= 8 M. Every comparison is written so that a NaN input fails it.
BHR_WFG_FN bool WfShortcutApplies(float M, float a, float3 x0, float3 d, float reach)
{
    WfGeom g    = WfMakeGeom(x0, d);
    float  lineB = g.cosT > 0.0f ? g.r0 * g.sinT : g.r0;
    float  lim  = kWfMinB * M;
    if (!(lineB > reach && g.r0 > reach && lineB >= lim))
        return false;
    if (!(WfImpactB(M, g.r0, g.sinT) >= lim))
        return false;
    if (a != 0.0f)
    {
        // The stretched shifted lens of WeakFieldBendKerr: x0 - 4/3 s, s = a (d.y, -d.x, 0).
        float3 xk = x0 - (4.0f / 3.0f) * (a * float3(d.y, -d.x, 0.0f));
        WfGeom gk = WfMakeGeom(xk, d);
        if (!(WfImpactB(M, gk.r0, gk.sinT) >= lim))
            return false;
    }
    return true;
}

// The shortcut's result is used only when every component is finite.
BHR_WFG_FN bool WfBendFinite(WfBend r)
{
    return WfFinite(r.alpha) && WfFinite(r.dir.x) && WfFinite(r.dir.y) && WfFinite(r.dir.z);
}

#ifdef __cplusplus
} // namespace bhr::wfk
#endif
#undef BHR_WFG_FN
#undef BHR_WFG_CONST

#endif
