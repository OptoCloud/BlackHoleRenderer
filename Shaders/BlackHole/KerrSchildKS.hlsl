// BlackHole/KerrSchildKS.hlsl - ingoing Cartesian Kerr-Schild metric (FP64).
//
// GPU port of Source/Physics/KerrSchild.{h,cpp}, validated on the CPU against a
// finite-difference oracle.
//
// Conventions: G=c=1, signature (-,+,+,+), spin axis +z, index order (t,x,y,z),
// 4-vectors stored as double4 with [0]=t. All strong-field math is double.

#ifndef BLACKHOLE_KERR_SCHILD_KS_HLSL
#define BLACKHOLE_KERR_SCHILD_KS_HLSL

// DXC lowers sqrt(double) through float. Refine a float seed using double
// arithmetic so cancellation in the null constraint is not limited to FP32.
// The float seed only covers ~1e-38..3e38, so x is first scaled by an exact power of 4
// into [2^-60, 2^60] (sqrt then rescales by the matching power of 2: no rounding).
// Smallest magnitude used as a divide guard: far below any real value, but it must
// be representable (1e-300 is zero in single precision).
#ifdef KS_FP32
#define KS_TINY 1e-30
#else
#define KS_TINY 1e-300
#endif

double SqrtKS(double x)
{
    if (x <= 0.0) return 0.0;
#ifdef KS_FP32
    return sqrt(x);     // single-precision build (SparseTransportF32): native sqrt is exact enough
#else
    double scale = 1.0;
    [loop] while (x > 1.152921504606847e18) { x *= 8.673617379884035e-19; scale *= 1073741824.0; }   // 4^-30, 2^30
    [loop] while (x < 8.673617379884035e-19) { x *= 1.152921504606847e18; scale *= 9.313225746154785e-10; } // 4^30, 2^-30
    double s = (double) sqrt((float) x);
    s = 0.5 * (s + x / s);
    s = 0.5 * (s + x / s);
    return s * scale;
#endif
}

double LengthKS(double3 v) { return SqrtKS(dot(v, v)); }

// Minkowski inner product eta_{mu nu} a^mu b^nu  (= a^mu b_mu with eta).
double EtaDot(double4 a, double4 b)
{
    return -a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
}

// Plain component sum a[i] b[i] (used for l . p contractions).
double SumDot(double4 a, double4 b)
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
}

// Implicit Kerr radius: larger positive root of
//   r^4 - (rho^2 - a^2) r^2 - a^2 z^2 = 0.
double KerrRadiusKS(double3 pos, double a)
{
    double rho2 = pos.x * pos.x + pos.y * pos.y + pos.z * pos.z;
    double A    = rho2 - a * a;
    // S = sqrt(A^2 + 4 a^2 z^2). A^2 overflows in float beyond r ~ 4e9 M: far out take |A| out
    // of the root (|A| >= 2 |a z| keeps the ratio at most 1).
    double t    = 2.0 * a * pos.z;
    double S    = abs(A) >= abs(t) && A != 0.0 ? abs(A) * SqrtKS(1.0 + (t / A) * (t / A))
                                               : SqrtKS(A * A + t * t);
    // A < 0 (inside the ring radius, deep inside the horizon): A + S cancels, so use
    // r^2 = 2 a^2 z^2 / (S - A) there (Physics/KerrSchild.h KerrRadius, same form).
    double r2   = A >= 0.0 ? 0.5 * (A + S) : (S - A > 0.0 ? 2.0 * a * a * pos.z * pos.z / (S - A) : 0.0);
    if (r2 < 0.0) r2 = 0.0;
    return SqrtKS(r2);
}

// Gradient of the Kerr radius, written once. Differentiating r^4 - (rho^2 - a^2) r^2 - a^2 z^2 = 0
// gives Sigma dr/dx^i = (x r, y r, z (r^2 + a^2) / r) with
//   Sigma = 2 r^2 - (rho^2 - a^2) = r^2 + a^2 z^2 / r^2 = sqrt((rho^2 - a^2)^2 + 4 a^2 z^2).
// SigmaGradRKS returns that numerator (contracted with dx/dlambda it is the Boyer-Lindquist
// Sigma dr/dlambda); divide by KerrSigmaKS for dr/dx^i.
double KerrSigmaKS(double3 pos, double r, double a)
{
    return 2.0 * r * r - (dot(pos, pos) - a * a);
}

double3 SigmaGradRKS(double3 pos, double r, double a)
{
    double rSafe = (r < KS_TINY) ? KS_TINY : r;
    return double3(pos.x * r, pos.y * r, pos.z * (r * r + a * a) / rSafe);
}

// Geometry at a point: r, scalar f, and the null vector in both index positions.
struct KSPoint
{
    double  r;
    double  f;
    double4 l_up;   // l^mu  = (-1, lx, ly, lz)
    double4 l_dn;   // l_mu  = ( 1, lx, ly, lz)
};

KSPoint EvalKS(double3 pos, double M, double a)
{
    KSPoint k;
    k.r = KerrRadiusKS(pos, a);
    double r  = k.r;
    double r2 = r * r;
    double W  = r2 + a * a;
    double Q  = r2 * r2 + a * a * pos.z * pos.z;

    k.f = (Q > 0.0) ? (2.0 * M * r2 * r / Q) : 0.0;

    double lx = (r * pos.x + a * pos.y) / W;
    double ly = (r * pos.y - a * pos.x) / W;
    double lz = (r > 0.0) ? (pos.z / r) : 0.0;

    k.l_up = double4(-1.0, lx, ly, lz);
    k.l_dn = double4( 1.0, lx, ly, lz);
    return k;
}

// Redshift g = nu_obs / nu_emit of light from an emitter at rest in these coordinates
// (u = (1,0,0,0) / sqrt(-g_tt)) seen by a camera that measures photon energy E (the
// conserved -p_t, 1 for the unit-frequency camera). In Kerr-Schild g_tt = -(1 - f) with
// f = 2 M r^3 / (r^4 + a^2 z^2), so g = sqrt(1 - f) / E: off the equator and at high spin
// this differs from the Schwarzschild sqrt(1 - 2M/r). Inside the ergosphere (f >= 1) no
// static emitter exists; 1 - f is floored there, so such a surface renders as deeply
// redshifted (near black), the limit of an emitter approaching the static limit.
double StaticEmitterRedshiftKS(double3 pos, double M, double a, double E)
{
    double r  = KerrRadiusKS(pos, a);
    double r2 = r * r;
    double Q  = r2 * r2 + a * a * pos.z * pos.z;
    double f  = (Q > 0.0) ? (2.0 * M * r2 * r / Q) : 1.0;
    return SqrtKS(max(1.0 - f, 1e-4)) / max(E, 1e-6);
}

// Spatial derivatives needed for dp/dlambda:
//   df[i]    = d f / d x^i           (i = 1,2,3; df[0] unused)
//   dl_up[i] = d l^mu / d x^i        (time component is 0)
struct KSDeriv
{
    double  df[4];
    double4 dl_up[4];
};

KSDeriv EvalKSDeriv(double3 pos, double M, double a, KSPoint k)
{
    double x = pos.x, y = pos.y, z = pos.z;
    double rho2 = x * x + y * y + z * z;
    double A    = rho2 - a * a;

    double r  = k.r;
    double r2 = r * r;
    double W  = r2 + a * a;
    double Q  = r2 * r2 + a * a * z * z;

    double D     = 2.0 * r2 - A;             // = sqrt((rho^2-a^2)^2 + 4 a^2 z^2)
    double Dsafe = (abs(D) < KS_TINY) ? KS_TINY : D;
    double rSafe = (r < KS_TINY) ? KS_TINY : r;

    // dr/dx^i (index 0 = dr/dt = 0).
    double4 drdx = double4(0.0, SigmaGradRKS(pos, r, a) / Dsafe);

    // df/dx^i in scaled form. f = 2 M r^3 / Q = 2 M / (r q) with q = Q / r^4 = 1 + s^2,
    // s = a z / r^2, so
    //   df/dx^i = -2 M (dr/dx^i (1 - 3 s^2) + 2 a s delta_i3 / r) / (r^2 q^2).
    // Every factor stays O(1) or O(1/r): the direct quotient formed Q^2 = r^8, which is
    // infinite in float beyond r = 6.6e4 M (zero force), and its numerator overflowed beyond
    // 2.1e6 M (inf / inf: a NaN force in the preview and VR tracer).
    double invR = 1.0 / rSafe;
    double s    = a * z * invR * invR;
    double q    = 1.0 + s * s;
    double pre  = -2.0 * M * invR * invR / (q * q);

    KSDeriv d;
    d.df[0] = 0.0;
    [unroll] for (int i = 1; i <= 3; ++i)
        d.df[i] = pre * (drdx[i] * (1.0 - 3.0 * s * s) + ((i == 3) ? 2.0 * a * s * invR : 0.0));

    double W2 = W * W;
    d.dl_up[0] = double4(0.0, 0.0, 0.0, 0.0);
    [unroll] for (int i = 1; i <= 3; ++i)
    {
        double dr  = drdx[i];
        double dW  = 2.0 * r * dr;
        double dXc = (i == 1) ? 1.0 : 0.0;
        double dYc = (i == 2) ? 1.0 : 0.0;
        double dZc = (i == 3) ? 1.0 : 0.0;

        double dlx = ((dr * x + r * dXc + a * dYc) * W - (r * x + a * y) * dW) / W2;
        double dly = ((dr * y + r * dYc - a * dXc) * W - (r * y - a * x) * dW) / W2;
        double dlz = (dZc * r - z * dr) / (rSafe * rSafe);
        d.dl_up[i] = double4(0.0, dlx, dly, dlz);   // dl^t = 0
    }
    return d;
}

#endif // BLACKHOLE_KERR_SCHILD_KS_HLSL
