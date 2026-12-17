// BlackHole/PilotJacobian.hlsli - the linear lens map of one pixel, fitted to its pilot samples.
//
// Where the pilot samples of a pixel all see the same image of the sky, the map from a
// sub-pixel offset (px) to the exit direction is linear over the pixel: D(o) = D0 + jx o.x
// + jy o.y. TileTransport fits jx and jy (the Jacobian columns, rad per pixel) by least squares
// to the offsets o_k and the direction differences d_k of the pilots against the centre sample,
//     min sum |d_k - jx o_k.x - jy o_k.y|^2,
// the 2 x 2 normal equations solved in closed form, and keeps the fit only when its residual
// says the map really is linear there. Tests/TestGpuJacobian.cpp checks it on the GPU.

#ifndef BLACKHOLE_PILOT_JACOBIAN_HLSLI
#define BLACKHOLE_PILOT_JACOBIAN_HLSLI

// Smallest determinant of the normal matrix: below it the offsets lie nearly on one line and
// the Jacobian is blind across it. The four pilot offsets always give >= 0.057.
static const float kPilotMinDet = 2e-3;

// The normal matrix of the first n offsets, packed (sum x x, sum x y, sum y y).
float3 PilotNormal(float2 fo[4], uint n)
{
    float3 a = float3(0.0, 0.0, 0.0);
    [loop] for (uint k = 0u; k < n; ++k)
        a += float3(fo[k].x * fo[k].x, fo[k].x * fo[k].y, fo[k].y * fo[k].y);
    return a;
}

float PilotNormalDet(float3 a) { return a.x * a.z - a.y * a.y; }

// Fit the first nf pilots. False (jx = jy = 0, res2 = 0) when the offsets are too collinear.
// res2 is the sum of the squared residuals.
bool PilotJacobianFit(float2 fo[4], float3 fd[4], uint nf, out float3 jx, out float3 jy, out float res2)
{
    jx   = float3(0.0, 0.0, 0.0);
    jy   = float3(0.0, 0.0, 0.0);
    res2 = 0.0;
    float3 a    = PilotNormal(fo, nf);
    float  adet = PilotNormalDet(a);
    if (adet < kPilotMinDet)
        return false;
    float3 bx = float3(0.0, 0.0, 0.0), by = float3(0.0, 0.0, 0.0);
    [loop] for (uint k = 0u; k < nf; ++k) { bx += fd[k] * fo[k].x; by += fd[k] * fo[k].y; }
    jx = (bx * a.z - by * a.y) / adet;
    jy = (by * a.x - bx * a.y) / adet;
    [loop] for (uint k2 = 0u; k2 < nf; ++k2)
    {
        float3 e = fd[k2] - jx * fo[k2].x - jy * fo[k2].y;
        res2 += dot(e, e);
    }
    return true;
}

// Linear over the pixel? The fit's rms residual must stay below ~1.5% of a pixel step.
bool PilotFitIsLinear(float3 jx, float3 jy, float res2, uint nf)
{
    return res2 < 1.3e-4 * float(nf) * (dot(jx, jx) + dot(jy, jy));
}

#endif // BLACKHOLE_PILOT_JACOBIAN_HLSLI
