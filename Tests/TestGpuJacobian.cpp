// TestGpuJacobian.cpp - the pilot-sample Jacobian fit (Shaders/BlackHole/PilotJacobian.hlsli, the
// code TileTransport.hlsl runs on every pixel that draws its stars once) on the GPU, against an
// independent double-precision least-squares solve (QR by Gram-Schmidt, not the normal equations).
// Same harness as TestGpuShaders.cpp (Tests/GpuHarness.h).

#include "GpuHarness.h"

#include <fmt/format.h>

using namespace GpuHarness;

namespace {

using V3 = std::array<double, 3>;
constexpr double kMinDet = 2e-3;           // PilotJacobian.hlsli kPilotMinDet
constexpr double kLinearTol = 1.3e-4;      // PilotFitIsLinear
constexpr V3 kE = {0.36, 0.48, 0.8};       // the curvature direction of the kernel

struct Case
{
    double o[4][2];
    V3 jx, jy;
    double curvature;
    int nf;
};

struct Ref { V3 jx, jy; double res2, det; bool fit, linear; };

double Dot(const V3& a, const V3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// d_k as the kernel builds them, in double.
V3 Direction(const Case& c, int k)
{
    const double x = c.o[k][0], y = c.o[k][1], q = x * x + y * y;
    V3 d{};
    for (int i = 0; i < 3; ++i) d[i] = c.jx[i] * x + c.jy[i] * y + c.curvature * q * kE[i];
    return d;
}

// Least squares through the QR factorisation of the nf x 2 offset matrix, one direction
// component at a time.
Ref Reference(const Case& c)
{
    Ref r{};
    double sxx = 0, sxy = 0, syy = 0;
    for (int k = 0; k < c.nf; ++k) { sxx += c.o[k][0] * c.o[k][0]; sxy += c.o[k][0] * c.o[k][1]; syy += c.o[k][1] * c.o[k][1]; }
    r.det = sxx * syy - sxy * sxy;
    r.fit = r.det >= kMinDet;
    if (!r.fit) return r;
    double q1[4], q2[4];
    const double n1 = std::sqrt(sxx);
    double r12 = 0;
    for (int k = 0; k < c.nf; ++k) { q1[k] = c.o[k][0] / n1; r12 += q1[k] * c.o[k][1]; }
    double n2 = 0;
    for (int k = 0; k < c.nf; ++k) { q2[k] = c.o[k][1] - r12 * q1[k]; n2 += q2[k] * q2[k]; }
    n2 = std::sqrt(n2);
    for (int k = 0; k < c.nf; ++k) q2[k] /= n2;
    for (int i = 0; i < 3; ++i)
    {
        double t1 = 0, t2 = 0;
        for (int k = 0; k < c.nf; ++k) { const double d = Direction(c, k)[i]; t1 += q1[k] * d; t2 += q2[k] * d; }
        const double y = t2 / n2;                      // R [jx jy]^T = [t1 t2]^T, back substitution
        r.jy[i] = y;
        r.jx[i] = (t1 - r12 * y) / n1;
    }
    for (int k = 0; k < c.nf; ++k)
    {
        const V3 d = Direction(c, k);
        for (int i = 0; i < 3; ++i)
        {
            const double e = d[i] - r.jx[i] * c.o[k][0] - r.jy[i] * c.o[k][1];
            r.res2 += e * e;
        }
    }
    r.linear = r.res2 < kLinearTol * c.nf * (Dot(r.jx, r.jx) + Dot(r.jy, r.jy));
    return r;
}

In Pack(const Case& c)
{
    In in;
    in.v[0] = {c.o[0][0], c.o[0][1], c.o[1][0], c.o[1][1]};
    in.v[1] = {c.o[2][0], c.o[2][1], c.o[3][0], c.o[3][1]};
    in.v[2] = {c.jx[0], c.jx[1], c.jx[2], c.curvature};
    in.v[3] = {c.jy[0], c.jy[1], c.jy[2], static_cast<double>(c.nf)};
    return in;
}

// Scale of the map, rad per pixel: from a stretched ring pixel to the unlensed 1e-3.
Case RandomCase(std::mt19937& rng, int nf, double curvatureOverJ)
{
    std::uniform_real_distribution<double> off(-0.5, 0.5), comp(-1.0, 1.0), logScale(-4.0, -1.0);
    Case c{};
    for (auto& o : c.o) { o[0] = off(rng); o[1] = off(rng); }
    const double sx = std::pow(10.0, logScale(rng)), sy = std::pow(10.0, logScale(rng));
    for (int i = 0; i < 3; ++i) { c.jx[i] = comp(rng) * sx; c.jy[i] = comp(rng) * sy; }
    c.curvature = curvatureOverJ * std::sqrt(Dot(c.jx, c.jx) + Dot(c.jy, c.jy));
    c.nf = nf;
    return c;
}

double Norm(const V3& a) { return std::sqrt(Dot(a, a)); }

} // namespace

// Pilots that lie exactly on a linear map give that map back, with no residual (to float
// round-off), whether three or four offsets are used.
TEST(GpuShaders, PilotJacobianRecoversALinearLensMap)
{
    REQUIRE_GPU();
    std::mt19937 rng(7);
    std::vector<Case> cases;
    std::vector<In> in;
    while (cases.size() < 400)
    {
        Case c = RandomCase(rng, cases.size() % 2 ? 4 : 3, 0.0);
        if (Reference(c).det < 2.0 * kMinDet) continue;      // keep clear of the fit's own cut-off
        cases.push_back(c);
        in.push_back(Pack(c));
    }
    const auto out = GpuContext::Get().Run(TEST_PILOTJAC, in);
    double worst = 0.0;
    for (size_t i = 0; i < cases.size(); ++i)
    {
        const Case& c = cases[i];
        const double scale = Norm(c.jx) + Norm(c.jy);
        ASSERT_EQ(out[i].v[2][1], 1.0) << "case " << i;
        for (int k = 0; k < 3; ++k)
        {
            const double ex = std::abs(out[i].v[0][k] - c.jx[k]) / scale, ey = std::abs(out[i].v[1][k] - c.jy[k]) / scale;
            worst = std::max({worst, ex, ey});
            EXPECT_LT(std::max(ex, ey), 2e-4) << "case " << i << " nf " << c.nf << " component " << k;
        }
        EXPECT_LT(out[i].v[2][0], 1e-8 * scale * scale) << "case " << i;
        EXPECT_EQ(out[i].v[2][2], 1.0) << "a linear map must pass the linearity test, case " << i;
    }
    fmt::print("[ JACOBIAN ] linear maps: worst component error {:.2e} of |jx|+|jy|\n", worst);
}

// A map with curvature: the GPU fit equals the double-precision least-squares fit, its residual
// the reference's, and the linearity verdict the reference's wherever the reference's residual is
// not within 25% of the threshold (float round-off cannot decide those). Both verdicts must occur.
TEST(GpuShaders, PilotJacobianFitsACurvedMapLikeLeastSquaresAndFlagsIt)
{
    REQUIRE_GPU();
    std::mt19937 rng(11);
    std::vector<Case> cases;
    std::vector<In> in;
    for (int n = 0; n < 600; ++n)
    {
        // curvature relative to |J| from 3e-3 (linear) to 0.3 (not): the threshold sits near 0.02.
        const double rel = std::pow(10.0, -2.5 + 2.0 * (n % 20) / 19.0);
        Case c = RandomCase(rng, n % 3 ? 4 : 3, rel);
        if (Reference(c).det < 2.0 * kMinDet) { --n; continue; }
        cases.push_back(c);
        in.push_back(Pack(c));
    }
    const auto out = GpuContext::Get().Run(TEST_PILOTJAC, in);
    int checked = 0, linear = 0, curved = 0;
    for (size_t i = 0; i < cases.size(); ++i)
    {
        const Case& c = cases[i];
        const Ref r = Reference(c);
        const double scale = Norm(r.jx) + Norm(r.jy);
        for (int k = 0; k < 3; ++k)
        {
            EXPECT_NEAR(out[i].v[0][k], r.jx[k], 3e-4 * scale) << "case " << i << " jx " << k;
            EXPECT_NEAR(out[i].v[1][k], r.jy[k], 3e-4 * scale) << "case " << i << " jy " << k;
        }
        const double ratio = r.res2 / (kLinearTol * c.nf * (Dot(r.jx, r.jx) + Dot(r.jy, r.jy)));
        if (ratio > 0.8 && ratio < 1.25) continue;
        ++checked;
        (r.linear ? linear : curved)++;
        EXPECT_EQ(out[i].v[2][2] == 1.0, r.linear) << "case " << i << " residual/threshold " << ratio;
    }
    fmt::print("[ JACOBIAN ] curved maps: {} verdicts checked ({} linear, {} curved)\n", checked, linear, curved);
    EXPECT_GT(linear, 50);
    EXPECT_GT(curved, 50);
}

// Offsets on one line through the centre leave the map blind across it: no fit with three, a fit
// with the fourth offset, and the cut-off at the determinant 2e-3 (the fit is kept exactly when the
// determinant reaches it). The determinant the kernel reports is the closed form's.
TEST(GpuShaders, PilotJacobianNeedsOffsetsThatSpanThePixel)
{
    REQUIRE_GPU();
    std::mt19937 rng(5);
    std::uniform_real_distribution<double> off(-0.5, 0.5), ang(0.0, 3.14159265);
    std::vector<Case> cases;
    std::vector<In> in;
    for (int n = 0; n < 300; ++n)
    {
        Case c = RandomCase(rng, 3, 0.0);
        // Three offsets close to a line at angle `a`, spread across it by `w` (the determinant
        // scales as w^2, so w sweeps it through the cut-off).
        const double a = ang(rng), w = 0.002 + 0.6 * (n % 30) / 29.0;
        const double along[3] = {off(rng), off(rng), off(rng)}, across[3] = {off(rng) * w, off(rng) * w, off(rng) * w};
        for (int k = 0; k < 3; ++k)
        {
            c.o[k][0] = along[k] * std::cos(a) - across[k] * std::sin(a);
            c.o[k][1] = along[k] * std::sin(a) + across[k] * std::cos(a);
        }
        c.o[3][0] = -0.3 * std::sin(a); c.o[3][1] = 0.3 * std::cos(a);     // the fourth sample, off the line
        cases.push_back(c);
        in.push_back(Pack(c));
        Case four = c; four.nf = 4;
        cases.push_back(four);
        in.push_back(Pack(four));
    }
    const auto out = GpuContext::Get().Run(TEST_PILOTJAC, in);
    int kept3 = 0, dropped3 = 0, kept4 = 0;
    for (size_t i = 0; i < cases.size(); ++i)
    {
        const Ref r = Reference(cases[i]);
        EXPECT_NEAR(out[i].v[2][3], r.det, 1e-5 + 1e-4 * r.det) << "case " << i;
        if (std::abs(r.det - kMinDet) < 2e-5) continue;
        EXPECT_EQ(out[i].v[2][1] == 1.0, r.fit) << "case " << i << " nf " << cases[i].nf << " det " << r.det;
        if (cases[i].nf == 3) (r.fit ? kept3 : dropped3)++;
        else kept4 += r.fit;
    }
    fmt::print("[ JACOBIAN ] three offsets: {} fitted, {} refused; with the fourth: {} of 300 fitted\n", kept3, dropped3, kept4);
    EXPECT_GT(kept3, 20);
    EXPECT_GT(dropped3, 20);
    EXPECT_EQ(kept4, 300);
}
