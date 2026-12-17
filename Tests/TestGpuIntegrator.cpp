// TestGpuIntegrator.cpp - GPU tests of the shipped IntegrateKS (Shaders/BlackHole/GeodesicKS.hlsl)
// beyond what TestGpuShaders.cpp covers: how its thin-disk crossing converges as the step caps
// shrink, and the keep-the-smallest-step path when every retry of a step is rejected.
//
// Same harness as TestGpuShaders.cpp (Tests/GpuHarness.h). Every dispatch is a few thousand
// RK4 steps per thread at most, far below the Windows TDR limit.

#include "GpuHarness.h"

#include <fmt/format.h>
#include <chrono>
#include <cstdio>

using namespace GpuHarness;

namespace {

// Camera rays from `rho` at elevation `elev` (rad above the plane), aimed at the hole and
// offset by (da, db) rad across the line of sight (da horizontal, db vertical).
In AimedCamera(double rho, double elev, double da, double db, double M, double a)
{
    const double ce = std::cos(elev), se = std::sin(elev);
    const double px = rho * ce, pz = rho * se;                   // camera at (px, 0, pz)
    const double ax = -ce, az = -se;                              // toward the hole
    const double hx = 0.0, hy = 1.0, hz = 0.0;                    // horizontal across
    const double vx = -se, vz = ce;                               // vertical across (perp. to a, h)
    double dx = ax + da * hx + db * vx, dy = da * hy, dz = az + da * hz + db * vz;
    const double l = std::sqrt(dx * dx + dy * dy + dz * dz);
    return CamIn(px, 0.0, pz, M, dx / l, dy / l, dz / l, a);
}

} // namespace

// The disk crossing radius and redshift converge at RK4's order. Every step cap of IntegrateKS
// (the radius, speed and force caps, the near-plane cap) is scaled by s = 1, 1/2, 1/4, 1/8 through
// KS_STEP_SCALE (1 in the renderer), with the drift test disabled so the steps are exactly the
// scaled caps, the same rays are traced with the thin opaque disk on, and the crossing radius r_c
// and the redshift g(r_c, lambda, E) are compared across scales.
//
// Reference: the global error of RK4 is C h^4 + O(h^5), and the cubic Hermite curve the crossing
// is located on has the same order, so q(h) = q0 + C h^4 + O(h^5) and
//   (q(2h) - q(h)) / (q(h) - q(h/2)) = 16 (1 + O(h)).
// The quotient is formed from the root-mean-square of the differences over all rays (one ray
// alone has phase noise: where in its last step the crossing falls changes the Hermite term).
// lambda = L_z / E and E are conserved, so only r_c carries integrator error into g.
//
// That needs the root on the curve itself (40 bisections). The renderer takes 10
// (KS_CROSS_BISECTIONS), which leaves the crossing 2^-11 of a step from the root: a first-order
// term, checked here against that bound with the near-plane step of at most 0.15 M.
TEST(GpuShaders, DiskCrossingConvergesAtTheIntegratorsOrder)
{
    REQUIRE_GPU();
    const double M = 1.0, a = 0.9, inner = 2.5, outer = 40.0;
    const double scales[] = {1.0, 0.5, 0.25, 0.125};

    std::vector<In> cam;
    for (int ia = -8; ia <= 8; ++ia)
        for (int ib = -6; ib <= 6; ++ib)
            cam.push_back(AimedCamera(60.0, 0.35, 0.012 * ia, 0.012 * ib + 0.04, M, a));
    const auto rays = GpuContext::Get().Run(TEST_CAMRAY, cam);

    auto trace = [&](double s, double bisections) {
        std::vector<In> in;
        for (size_t i = 0; i < cam.size(); ++i)
        {
            In c;
            c.v[0] = cam[i].v[0];
            c.v[1] = rays[i].v[0];
            c.v[2] = {a, Horizon(M, a), 120.0, 0.5};
            c.v[3] = {bisections, s, inner, outer};
            in.push_back(c);
        }
        return GpuContext::Get().Run(TEST_DISKCROSS, in);
    };
    std::vector<std::vector<Out>> out;
    auto t0 = std::chrono::steady_clock::now();
    for (double s : scales)
    {
        out.push_back(trace(s, 40.0));
        const auto t1 = std::chrono::steady_clock::now();
        fmt::print("[ DISKCONV ] scale {:.2f} dispatch {:.0f} ms\n", s, std::chrono::duration<double, std::milli>(t1 - t0).count());
        t0 = t1;
    }

    // Rays that hit the disk by the first (direct) image at every scale, inside the disk
    // away from its edges (the crossing must not wander across the rim as the step changes).
    std::vector<size_t> use;
    for (size_t i = 0; i < cam.size(); ++i)
    {
        bool ok = true;
        for (size_t k = 0; k < out.size(); ++k)
        {
            const D4& o = out[k][i].v[0];
            ok = ok && static_cast<int>(o[0]) == KS_DISK && o[2] > inner + 1.0 && o[2] < outer - 4.0 && o[3] < 3.0;
        }
        if (ok) use.push_back(i);
    }
    {
        int hist[8] = {};
        for (size_t i = 0; i < cam.size(); ++i) ++hist[std::min(7, static_cast<int>(out[1][i].v[0][0]))];
        fmt::print("[ DISKCONV ] outcomes at scale 1: absorbed {} escaped {} maxed {} disk {} star/obj {}; {} usable\n",
                    hist[KS_ABSORBED], hist[KS_ESCAPED], hist[KS_MAXED], hist[KS_DISK], hist[5] + hist[6], use.size());
    }
    ASSERT_GE(use.size(), 40u) << "too few rays hit the disk to measure convergence";

    double sumR[3] = {0, 0, 0}, sumG[3] = {0, 0, 0};
    double steps[4] = {0, 0, 0, 0};
    for (size_t i : use)
    {
        for (int d = 0; d < 3; ++d)
        {
            const double dr = out[d][i].v[0][2] - out[d + 1][i].v[0][2];
            const double dg = out[d][i].v[1][0] - out[d + 1][i].v[1][0];
            sumR[d] += dr * dr;
            sumG[d] += dg * dg;
        }
        for (int k = 0; k < 4; ++k) steps[k] += out[k][i].v[0][1];
    }
    const double n = static_cast<double>(use.size());
    double rmsR[3], rmsG[3];
    for (int d = 0; d < 3; ++d) { rmsR[d] = std::sqrt(sumR[d] / n); rmsG[d] = std::sqrt(sumG[d] / n); }
    fmt::print("[ DISKCONV ] {} rays, mean steps {:.0f} {:.0f} {:.0f} {:.0f} at scales 1 1/2 1/4 1/8\n", use.size(),
                steps[0] / n, steps[1] / n, steps[2] / n, steps[3] / n);
    fmt::print("[ DISKCONV ] rms r_c differences {:.3e} {:.3e} {:.3e}, ratios {:.2f} {:.2f}\n", rmsR[0], rmsR[1], rmsR[2],
                rmsR[0] / rmsR[1], rmsR[1] / rmsR[2]);
    fmt::print("[ DISKCONV ] rms g   differences {:.3e} {:.3e} {:.3e}, ratios {:.2f} {:.2f}\n", rmsG[0], rmsG[1], rmsG[2],
                rmsG[0] / rmsG[1], rmsG[1] / rmsG[2]);

    // The renderer's 10 bisections, at its own step caps, against the root itself.
    const auto shipped = trace(1.0, 10.0);
    double worst = 0.0;
    for (size_t i : use) worst = std::max(worst, std::abs(shipped[i].v[0][2] - out[0][i].v[0][2]));
    fmt::print("[ DISKCONV ] 10 bisections against the root: worst |dr_c| {:.2e} M\n", worst);
    EXPECT_LE(worst, 0.15 * M / 2048.0);

    // The finest difference must stand well above fp64 round-off for the ratio to mean anything.
    EXPECT_GT(rmsR[2], 1e-11);
    // Band: the O(h) correction to the ratio of 16. The measured ratios are printed above.
    for (int d = 0; d < 2; ++d)
    {
        EXPECT_NEAR(rmsR[d] / rmsR[d + 1], 16.0, 4.0) << "crossing radius, scale pair " << d;
        EXPECT_NEAR(rmsG[d] / rmsG[d + 1], 16.0, 4.0) << "redshift, scale pair " << d;
    }
}

// When every retry of a step is rejected, IntegrateKS keeps the smallest-step result and goes on
// (fp32 round-off near the photon ring used to kill such a ray: a blinking black pixel). The drift
// tolerance is replaced by 1e-300, below any attainable drift, so every step takes nine attempts
// (h, h/2, ..., h/256) and the last stands. Then the ray must still end as the radial potential says
// (escape or capture) and its step count must show the exhaustion path ran (caps 8x larger and
// steps 256x smaller: 32x as many steps; without the path it would be 1/8 as many, or the ray
// would have been dropped). Its accepted steps are 8x the caps halved eight times, exactly 1/32
// of the caps, so it must take the steps of a normally controlled run with the caps scaled by
// 1/32: the same number of them, and the same escape direction to the float the result carries.
// Keeping any other attempt (a larger step) changes both.
TEST(GpuShaders, IntegratorKeepsTheSmallestStepWhenEveryRetryIsRejected)
{
    REQUIRE_GPU();
    const double M = 1.0, a = 0.7, rEscape = 25.0;
    std::vector<In> cam;
    for (int i = 0; i < 24; ++i)
        cam.push_back(AimedCamera(10.0, 0.0, 0.0, 0.0, M, a));
    // Rays from 10 M aimed at impact parameters 3 .. 14 M (some captured, most escape), in the
    // plane and tilted: offset the aim angle across the line of sight.
    for (size_t i = 0; i < cam.size(); ++i)
    {
        const double ang = 0.3 + 1.0 * static_cast<double>(i % 12) / 11.0 * 0.9;   // aim angle off the hole
        cam[i] = AimedCamera(10.0, 0.0, std::sin(ang) / std::cos(ang), 0.0, M, a);
        if (i >= 12) cam[i] = AimedCamera(10.0, 0.6, std::sin(ang) / std::cos(ang), 0.2, M, a);
    }
    const auto rays = GpuContext::Get().Run(TEST_CAMRAY, cam);

    auto run = [&](double tol, double scale, double maxSteps) {
        std::vector<In> in;
        for (size_t i = 0; i < cam.size(); ++i)
        {
            In c;
            c.v[0] = cam[i].v[0];
            c.v[1] = rays[i].v[0];
            c.v[2] = {a, Horizon(M, a), rEscape, 0.5};
            c.v[3] = {maxSteps, tol, scale, 0.0};
            in.push_back(c);
        }
        return GpuContext::Get().Run(TEST_REJECT, in);
    };
    // The forced run takes caps 8x larger so that its 256x smaller final steps cost only 32x the
    // normal step count (the retries still run nine attempts a step); each step ends at h / 32.
    // The step budget bounds the dispatch time (a ray that ran away would otherwise reach the
    // watchdog): the forced run gets 40x the longest normal ray, and never more than 8000 steps.
    const auto normal = run(1e-8, 1.0, 4000.0);   // KS_H_TOL of the fp64 build
    double longest = 0.0;
    for (const Out& o : normal) longest = std::max(longest, o.v[0][1]);
    const auto t0 = std::chrono::steady_clock::now();
    const auto forced = run(1e-300, 8.0, std::min(40.0 * longest, 8000.0));
    fmt::print("[ REJECT   ] longest normal ray {:.0f} steps, forced dispatch {:.0f} ms\n", longest,
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());

    const auto fine = run(1e-8, 1.0 / 32.0, std::min(40.0 * longest, 8000.0));
    const double bound = 4.0 * std::ldexp(1.0, -24);   // a few float ulps of the unit direction

    int escaped = 0, captured = 0;
    double worstAng = 0.0;
    for (size_t i = 0; i < cam.size(); ++i)
    {
        const auto& p = cam[i].v[0];
        const Conserved c = ConservedOf(p[0], p[1], p[2], rays[i].v[0], M, a);
        const int want = AnalyticFate(EvalRef(p[0], p[1], p[2], M, a).r, c.L / c.E, c.Q / (c.E * c.E), M, a);
        const int outN = static_cast<int>(normal[i].v[0][0]), outF = static_cast<int>(forced[i].v[0][0]);
        if (want < 0) continue;                              // too near the separatrix to call
        const int wantOutcome = want == 1 ? KS_ESCAPED : KS_ABSORBED;
        EXPECT_EQ(outN, wantOutcome) << "ray " << i << " normal tolerance";
        EXPECT_EQ(outF, wantOutcome) << "ray " << i << " every retry rejected (steps " << forced[i].v[0][1] << ")";
        const double stepsN = normal[i].v[0][1], stepsF = forced[i].v[0][1];
        // (A ray the capture shortcut ends before its first step takes none either way.)
        if (stepsN > 0.0)
        {
            EXPECT_EQ(stepsF, fine[i].v[0][1]) << "ray " << i << ": not the 1/32 step sequence";
            EXPECT_GT(stepsF, 8.0 * stepsN) << "ray " << i << ": the reject-exhaustion path did not run";
        }
        if (want == 1 && outN == KS_ESCAPED && outF == KS_ESCAPED)
        {
            ++escaped;
            const D4& dn = fine[i].v[1];
            const D4& df = forced[i].v[1];
            const double dot = std::min(1.0, dn[0] * df[0] + dn[1] * df[1] + dn[2] * df[2]);
            const double cx = dn[1] * df[2] - dn[2] * df[1], cy = dn[2] * df[0] - dn[0] * df[2],
                         cz = dn[0] * df[1] - dn[1] * df[0];
            const double ang = std::atan2(std::sqrt(cx * cx + cy * cy + cz * cz), dot);
            worstAng = std::max(worstAng, ang);
            EXPECT_EQ(static_cast<int>(fine[i].v[0][0]), KS_ESCAPED) << "ray " << i;
            EXPECT_LE(ang, bound) << "ray " << i << " escape directions differ by " << ang << " rad";
        }
        else if (want == 0) ++captured;
    }
    fmt::print("[ REJECT   ] {} escaping and {} captured rays checked, worst direction difference {:.2e} rad (bound {:.2e})\n",
                escaped, captured, worstAng, bound);
    EXPECT_GT(escaped, 8);
    EXPECT_GT(captured, 0);
}

namespace {

// Unit directions off the axis and off the plane, for the far-range tests below.
constexpr double kFarDirs[4][3] = {{1.0, 0.0, 0.0}, {0.6, 0.48, 0.64}, {-0.3, 0.2, -0.9327379}, {0.0, 0.8, 0.6}};

D4 UnitOf(double x, double y, double z)
{
    const double l = std::sqrt(x * x + y * y + z * z);
    return {x / l, y / l, z / l, 0.0};
}

double AngleBetween(const D4& u, const D4& v)
{
    const double cx = u[1] * v[2] - u[2] * v[1], cy = u[2] * v[0] - u[0] * v[2], cz = u[0] * v[1] - u[1] * v[0];
    return std::atan2(std::sqrt(cx * cx + cy * cy + cz * cz), u[0] * v[0] + u[1] * v[1] + u[2] * v[2]);
}

} // namespace

// The fp32 build (preview and VR) evaluates the metric's force far from the hole. Its derivative
// of f = 2 M r^3 / (r^4 + a^2 z^2) used to form (r^4 + a^2 z^2)^2 = r^8, which is infinite in
// float beyond r = 6.6e4 M (the force became exactly 0) and made the numerator overflow beyond
// about 2.1e6 M (inf / inf: a NaN force). The force of the fp32 kernel must match the fp64 one.
//
// Bound: the force is about fifty float operations on terms of size 2 M / r^2 |P|^2 (two of them,
// 1/2 df (l.P)^2 and f (l.P) (dl.P), which may cancel), so 256 float ulps of 4 M / r^2 |P|^2
// covers the rounding (the float positions shift r by one ulp, a 2e-7 relative change of it).
TEST(GpuShadersF32, MetricForceMatchesDoublePrecisionFarFromTheHole)
{
    REQUIRE_GPU();
    const double M = 1.0, a = 0.9;
    const double radii[] = {1e3, 1e5, 1e6, 1e7, 1e9};
    std::vector<In> in;
    for (double r : radii)
        for (const auto& d : kFarDirs)
            for (int k = 0; k < 2; ++k)
            {
                const D4 n = UnitOf(d[0], d[1], d[2]);
                // Outward along the radius, or across it (perpendicular, in the plane of n and z).
                const D4 t = k == 0 ? n : UnitOf(-n[2] * n[0], -n[2] * n[1], n[0] * n[0] + n[1] * n[1] + 0.3);
                In c;
                c.v[0] = {r * n[0], r * n[1], r * n[2], M};
                c.v[1] = {-1.0, t[0], t[1], t[2]};
                c.v[2] = {a, 0.0, 0.0, 0.0};
                in.push_back(c);
            }
    const auto d64 = GpuContext::Get().Run(TEST_EVAL, in);
    const auto d32 = GpuContext::Get().Run(TEST_EVAL, in, true);
    double worst = 0.0;
    for (size_t i = 0; i < in.size(); ++i)
    {
        const double r = std::sqrt(in[i].v[0][0] * in[i].v[0][0] + in[i].v[0][1] * in[i].v[0][1] + in[i].v[0][2] * in[i].v[0][2]);
        const D4& P = in[i].v[1];
        const double scale = 4.0 * M / (r * r) * (P[0] * P[0] + P[1] * P[1] + P[2] * P[2] + P[3] * P[3]);
        double err = 0.0;
        for (int j = 1; j <= 3; ++j)
        {
            const double f = d32[i].v[4][j];
            ASSERT_TRUE(std::isfinite(f)) << "r " << r << " case " << i << " component " << j;
            err = std::max(err, std::abs(f - d64[i].v[4][j]));
        }
        worst = std::max(worst, err / scale);
        EXPECT_LE(err, 256.0 * std::ldexp(1.0, -24) * scale)
            << "r " << r << " case " << i << ": fp32 force " << d32[i].v[4][1] << " " << d32[i].v[4][2] << " " << d32[i].v[4][3]
            << ", fp64 " << d64[i].v[4][1] << " " << d64[i].v[4][2] << " " << d64[i].v[4][3];
    }
    fmt::print("[ F32 FAR  ] worst force difference {:.2e} of 4 M / r^2 |P|^2\n", worst);

    // The Kerr radius itself, to 1e15 M: sqrt((rho^2 - a^2)^2 + 4 a^2 z^2) overflowed in float
    // beyond about 4e9 M. Against the fp64 reference to a few float ulps.
    std::vector<In> rin;
    for (double r : {1e3, 1e9, 1e12, 1e15})
        for (const auto& d : kFarDirs)
        {
            const D4 n = UnitOf(d[0], d[1], d[2]);
            In c;
            c.v[1] = {r * n[0], r * n[1], r * n[2], a};
            rin.push_back(c);
        }
    const auto r32 = GpuContext::Get().Run(TEST_SCALAR, rin, true);
    for (size_t i = 0; i < rin.size(); ++i)
    {
        const D4& p = rin[i].v[1];
        const double want = EvalRef(p[0], p[1], p[2], M, a).r;
        EXPECT_NEAR(r32[i].v[0][1], want, 4.0 * std::ldexp(1.0, -24) * want) << "Kerr radius at r " << want;
    }
}

// A ray far from the hole in the fp32 build: it leaves the escape sphere (1.5x its start radius)
// in a few steps of about 0.1 r each, in the direction the fp64 build finds. Before the force
// was rescaled, rays beyond 2.1e6 M turned NaN and ran to the step limit at nine RK4 attempts a
// step (black pixels, full GPU load). A NaN ray must end on its first step.
//
// Bound: under ten steps, each rounding the direction by a few float ulps: 32 ulps (2^-19 rad).
TEST(GpuShadersF32, RaysFarFromTheHoleEscapeInAFewSteps)
{
    REQUIRE_GPU();
    const double M = 1.0, a = 0.9;
    const double radii[] = {1e5, 1e7, 1e9};
    const double tilts[] = {0.0, 0.5, 1.0};       // rad off the outward radius
    std::vector<In> cam;
    for (double r : radii)
        for (const auto& d : kFarDirs)
            for (double tilt : tilts)
            {
                const D4 n = UnitOf(d[0], d[1], d[2]);
                const D4 t = UnitOf(-n[2] * n[0], -n[2] * n[1], n[0] * n[0] + n[1] * n[1] + 0.3);
                const D4 w = UnitOf(std::cos(tilt) * n[0] + std::sin(tilt) * t[0], std::cos(tilt) * n[1] + std::sin(tilt) * t[1],
                                    std::cos(tilt) * n[2] + std::sin(tilt) * t[2]);
                cam.push_back(CamIn(r * n[0], r * n[1], r * n[2], M, w[0], w[1], w[2], a));
            }
    const auto rays = GpuContext::Get().Run(TEST_CAMRAY, cam);
    std::vector<In> in;
    for (size_t i = 0; i < cam.size(); ++i)
    {
        const D4& p = cam[i].v[0];
        In c;
        c.v[0] = p;
        c.v[1] = rays[i].v[0];
        c.v[2] = {a, Horizon(M, a), 1.5 * std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]), 0.5};
        c.v[3] = {64.0, 0.0, 0.0, 0.0};
        in.push_back(c);
    }
    In bad = in[0];                                   // a NaN momentum
    bad.v[1] = {std::nan(""), std::nan(""), std::nan(""), std::nan("")};
    in.push_back(bad);

    const auto d = GpuContext::Get().Run(TEST_INTEGRATE, in);
    const auto f = GpuContext::Get().Run(TEST_INTEGRATE, in, true);
    double worst = 0.0, most = 0.0;
    for (size_t i = 0; i + 1 < in.size(); ++i)
    {
        EXPECT_EQ(static_cast<int>(d[i].v[0][0]), KS_ESCAPED) << "fp64 ray " << i;
        EXPECT_EQ(static_cast<int>(f[i].v[0][0]), KS_ESCAPED) << "fp32 ray " << i << " from r " << in[i].v[2][2] / 1.5;
        EXPECT_LT(f[i].v[0][1], 10.0) << "fp32 ray " << i << " from r " << in[i].v[2][2] / 1.5;
        most = std::max(most, f[i].v[2][0] / std::max(f[i].v[0][1], 1.0));
        const double ang = AngleBetween(f[i].v[1], d[i].v[1]);
        worst = std::max(worst, ang);
        EXPECT_LE(ang, std::ldexp(1.0, -19)) << "fp32 ray " << i << " from r " << in[i].v[2][2] / 1.5;
    }
    fmt::print("[ F32 FAR  ] worst escape direction difference {:.2e} rad, most attempts per step {:.2f}\n", worst, most);
    for (const auto* o : {&d, &f})
    {
        const Out& n = o->back();
        EXPECT_EQ(static_cast<int>(n.v[0][0]), KS_MAXED);
        EXPECT_LE(n.v[0][1], 1.0) << "a NaN ray ran " << n.v[0][1] << " steps";
        EXPECT_LE(n.v[2][0], 1.0) << "a NaN ray took " << n.v[2][0] << " RK4 attempts";
    }
}

// The fp32 build's Hamiltonian drift near the photon ring. A review expected it to sit at the
// round-off floor there, so that every step would run all nine attempts (h .. h/256, three RHS
// evaluations and a Hamiltonian each). Measured on near-critical rays (sweeps up to 10 rad), the
// fp32 tolerance (3e-5) is never reached: one attempt a step, fewer than the fp64 build takes with
// its 1e-8 tolerance. This keeps it so: the fp32 build spends at most twice the fp64 RHS
// evaluations per accepted step on the same rays.
TEST(GpuShadersF32, RetriesStayRareNearThePhotonRing)
{
    REQUIRE_GPU();
    const double M = 1.0, a = 0.7, rho = 30.0;
    std::vector<In> cam;
    // Aim angles around the critical one (impact parameter about 3.5 .. 7 M from 30 M).
    for (int i = 0; i < 256; ++i)
    {
        const double ang = std::asin((3.5 + 3.5 * i / 255.0) / rho);
        cam.push_back(AimedCamera(rho, (i % 2) ? 0.0 : 0.5, std::tan(ang), 0.0, M, a));
    }
    const auto rays = GpuContext::Get().Run(TEST_CAMRAY, cam);
    std::vector<In> in;
    for (size_t i = 0; i < cam.size(); ++i)
    {
        In c;
        c.v[0] = cam[i].v[0];
        c.v[1] = rays[i].v[0];
        c.v[2] = {a, Horizon(M, a), 60.0, 0.5};
        c.v[3] = {4000.0, 0.0, 0.0, 0.0};
        in.push_back(c);
    }
    const auto d = GpuContext::Get().Run(TEST_INTEGRATE, in);
    const auto f = GpuContext::Get().Run(TEST_INTEGRATE, in, true);
    double steps[2] = {0, 0}, rhs[2] = {0, 0};
    int used = 0;
    for (size_t i = 0; i < in.size(); ++i)
    {
        if (static_cast<int>(d[i].v[0][0]) == KS_MAXED || static_cast<int>(f[i].v[0][0]) == KS_MAXED) continue;
        ++used;
        const Out* o[2] = {&d[i], &f[i]};
        for (int k = 0; k < 2; ++k)
        {
            steps[k] += o[k]->v[0][1];
            rhs[k] += o[k]->v[0][1] + 3.0 * o[k]->v[2][0];   // k1 once a step, three per attempt
        }
    }
    const double perStep64 = rhs[0] / steps[0], perStep32 = rhs[1] / steps[1];
    fmt::print("[ F32 RING ] {} rays: RHS evaluations per accepted step fp64 {:.2f}, fp32 {:.2f}; steps {:.0f} / {:.0f}\n",
                used, perStep64, perStep32, steps[0], steps[1]);
    ASSERT_GT(used, 200);
    EXPECT_LE(perStep32, 2.0 * perStep64);
}

// At 100 M, z = 0.5 M, a nearly radial ray aimed just below the centre
// crosses the sheet on the near side. A global 0.15 M cap costs over 500
// steps just to reach the rim. Use the actual VR budget and renderer drift test.
TEST(GpuShadersF32, GrazingRayReachesThinDiskWithinVrBudget)
{
    REQUIRE_GPU();
    const auto cam = AimedCamera(100.0, 0.005, 0.0, -0.0007, 1.0, 0.0);
    In ray;
    ray.v[0] = cam.v[0];
    ray.v[1] = GpuContext::Get().Run(TEST_CAMRAY, {cam})[0].v[0];
    ray.v[2] = {0.0, 2.0, 120.0, 0.5};
    ray.v[3] = {192.0, 6.0, 20.0, 0.0};
    const auto result = GpuContext::Get().Run(TEST_INTEGRATE, {ray}, true)[0];
    // Independent fine-step crossing with 40 bisections in double precision.
    ray.v[3] = {40.0, 0.125, 6.0, 20.0};
    const auto reference = GpuContext::Get().Run(TEST_DISKCROSS, {ray})[0];
    ASSERT_EQ(reference.v[0][0], KS_DISK);
    ASSERT_EQ(result.v[0][0], KS_DISK);
    // Ten bisections locate the root within half a final interval. Allow
    // one more such interval for fp32 roundoff in the grazing trajectory.
    EXPECT_NEAR(result.v[2][2], reference.v[0][2], 0.15 / 1024.0);
}

// A radial outgoing Schwarzschild photon has constant positive dr/dlambda.
// It escapes even when launched below the photon sphere. Its radius never
// falls, so the camera check must be the only capture test.
TEST(GpuShaders, OutgoingRaySkipsCaptureRetests)
{
    REQUIRE_GPU();
    const auto cam = CamIn(2.5, 0.0, 0.0, 1.0, 1.0, 0.0, 0.0, 0.0);
    In ray;
    ray.v[0] = cam.v[0];
    ray.v[1] = GpuContext::Get().Run(TEST_CAMRAY, {cam})[0].v[0];
    ray.v[2] = {0.0, 2.0, 10.0, 0.5};
    ray.v[3][0] = 384.0;
    for (bool f32 : {false, true})
    {
        const auto result = GpuContext::Get().Run(TEST_INTEGRATE, {ray}, f32)[0];
        ASSERT_EQ(result.v[0][0], KS_ESCAPED);
        EXPECT_EQ(result.v[2][1], 1.0);
    }
}

// After every retry of a step is rejected the integrator keeps the smallest step. The thin-sheet
// crossing (Hermite curve over the step) and the gas must see that step, not the half of it the
// retry loop computed next. The forced run (every retry rejected, caps 8x larger, so each step is
// the cap / 32) and a normal run with the caps scaled by 1/32 take the same steps; their crossing
// radii must agree to fp64 round-off (the same arithmetic). With half the step the Hermite curve's
// tangents are halved and the crossing moves off the integrated curve.
TEST(GpuShaders, DiskCrossingUsesTheStepTakenWhenEveryRetryIsRejected)
{
    REQUIRE_GPU();
    const double M = 1.0, a = 0.9, inner = 2.5, outer = 40.0;
    std::vector<In> cam;
    // Aimed 0.1 .. 0.3 rad below the hole from 20 M, 0.35 rad above the plane: the near side of the
    // disk, a few M ahead (short rays, so the forced run's 32x more steps stay cheap).
    for (int ia = -3; ia <= 3; ++ia)
        for (int ib = 0; ib <= 4; ++ib)
            cam.push_back(AimedCamera(20.0, 0.35, 0.05 * ia, -0.1 - 0.05 * ib, M, a));
    const auto rays = GpuContext::Get().Run(TEST_CAMRAY, cam);
    auto trace = [&](double bisections, double s) {
        std::vector<In> in;
        for (size_t i = 0; i < cam.size(); ++i)
        {
            In c;
            c.v[0] = cam[i].v[0];
            c.v[1] = rays[i].v[0];
            c.v[2] = {a, Horizon(M, a), 120.0, 0.5};
            c.v[3] = {bisections, s, inner, outer};
            in.push_back(c);
        }
        return GpuContext::Get().Run(TEST_DISKCROSS, in);
    };
    const auto t0 = std::chrono::steady_clock::now();
    const auto forced = trace(-40.0, 8.0);
    fmt::print("[ REJECT   ] forced dispatch {:.0f} ms\n",
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    const auto fine = trace(40.0, 1.0 / 32.0);
    int hits = 0;
    double worst = 0.0;
    for (size_t i = 0; i < cam.size(); ++i)
    {
        EXPECT_EQ(forced[i].v[0][0], fine[i].v[0][0]) << "ray " << i;
        EXPECT_EQ(forced[i].v[0][1], fine[i].v[0][1]) << "ray " << i << ": not the same step sequence";
        if (static_cast<int>(fine[i].v[0][0]) != KS_DISK) continue;
        ++hits;
        const double dr = std::abs(forced[i].v[0][2] - fine[i].v[0][2]);
        worst = std::max(worst, dr);
        EXPECT_LE(dr, 1e-12 * fine[i].v[0][2]) << "ray " << i << " crossing radius " << fine[i].v[0][2];
    }
    fmt::print("[ REJECT   ] {} disk crossings, worst radius difference forced vs fine {:.2e} M\n", hits, worst);
    EXPECT_GT(hits, 8);
}
