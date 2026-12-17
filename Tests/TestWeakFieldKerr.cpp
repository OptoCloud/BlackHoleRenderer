// The closed-form far-field bending (Shaders/BlackHole/WeakFieldKerr.hlsli, the same source the
// GPU runs, compiled here in float) against the double precision geodesic integrator
// (Source/Physics/Geodesic.cpp): exact Schwarzschild bending at any observer distance, the
// spin terms against the model-error envelope WeakFieldModelError, and the radius
// WeakFieldAutoB asks for. The previous series is kept below to measure the gain.

#include <gtest/gtest.h>
#include <fmt/core.h>

#include "BlackHole/WeakFieldAuto.hlsli"
#include "BlackHole/WeakFieldKerr.hlsli"
#include "Physics/Geodesic.h"
#include "Physics/KerrSchild.h"

#include <algorithm>
#include <cmath>
#include <random>
#include <string>
#include <vector>

using namespace bhr;
using namespace bhr::physics;
namespace wf = bhr::wfk;

namespace {

constexpr double kPi = 3.14159265358979323846;

// The direction a past-directed ray (as the renderer traces from a camera) leaving x0 with the
// coordinate velocity d has at infinity: integrated to a large sphere, plus the first-order
// Schwarzschild tail that remains (the same correction the integrator applies at its escape sphere).
DVec3 ReferenceDirection(double M, double a, const DVec3& x0, const DVec3& d)
{
    const TMat4<double> g = Metric<double>(x0, M, a);
    double A = g[0][0], B = 0.0, C = 0.0;
    for (int i = 1; i < 4; ++i)
    {
        B += 2.0 * g[0][i] * d[i - 1];
        for (int j = 1; j < 4; ++j) C += g[i][j] * d[i - 1] * d[j - 1];
    }
    const double disc = std::sqrt(B * B - 4.0 * A * C);
    const double tdot = std::min((-B + disc) / (2.0 * A), (-B - disc) / (2.0 * A));   // past-directed
    const TVec4<double> p = Lower<double>(g, TVec4<double>(tdot, d.x, d.y, d.z));
    IntegratorConfig cfg;
    cfg.rEscape = std::max(2.0e4, 40.0 * glm::length(x0));
    cfg.maxSteps = 400000;
    cfg.relTol = 1e-11;
    cfg.absTol = 1e-13;
    cfg.nullTol = 1e-9;
    const IntegrationResult res = Integrate(MakeState(x0, p), M, a, cfg);
    EXPECT_EQ(res.outcome, Outcome::Escaped);
    const TVec4<double> v = Raise<double>(InverseMetric<double>(PosOf(res.state), M, a), res.state.p);
    DVec3 dir(v[1], v[2], v[3]);
    dir /= glm::length(dir);
    const DVec3 pos = PosOf(res.state);
    const double r = glm::length(pos);
    const DVec3 nr = pos / r;
    const double psi = std::acos(std::clamp(glm::dot(dir, nr), -1.0, 1.0));
    const double delta = (M / r) * (2.0 * std::tan(0.5 * psi) - std::sin(psi) * std::cos(psi));
    DVec3 perp = -nr - glm::dot(-nr, dir) * dir;
    const double pl = glm::length(perp);
    if (pl > 1e-300) dir = dir * std::cos(delta) + perp / pl * std::sin(delta);
    return dir;
}

double AngleBetween(const DVec3& u, const DVec3& v)
{
    return std::atan2(glm::length(glm::cross(u, v)), glm::dot(u, v));
}

struct Ray
{
    DVec3 x0, d;
    double b = 0.0, r0 = 0.0;
    bool incoming = true;
};

// An observer at distance r0 whose straight line passes the hole at b (incoming) or whose line
// has its closest approach behind it (outgoing); random orientation.
Ray MakeRay(std::mt19937& rng, double r0, double b, bool incoming)
{
    std::normal_distribution<double> n01;
    DVec3 n(n01(rng), n01(rng), n01(rng));
    n = glm::normalize(n);
    DVec3 e(n01(rng), n01(rng), n01(rng));
    e = glm::normalize(e - glm::dot(e, n) * n);
    const double sT = b / r0, cT = std::sqrt(1.0 - sT * sT) * (incoming ? 1.0 : -1.0);
    Ray r;
    r.x0 = r0 * n;
    r.d = cT * (-n) + sT * e;
    r.b = b;
    r.r0 = r0;
    r.incoming = incoming;
    return r;
}

// The float model on the float-rounded inputs, against the reference on the same inputs.
double ModelError(double a, const Ray& ray)
{
    const glm::vec3 x0f(ray.x0), df(ray.d);
    const DVec3 x0(x0f), d = glm::normalize(DVec3(df));
    const wf::WfBend m = wf::WeakFieldBendKerr(1.0f, static_cast<float>(a), x0f, df);
    return AngleBetween(DVec3(m.dir), ReferenceDirection(1.0, a, x0, d));
}

// The previous formula (post-Newtonian series, first-order spin), the gain is measured against it.
glm::vec3 OldSeries(float M, float a, glm::vec3 x0, glm::vec3 d)
{
    using glm::cross;
    using glm::dot;
    const float r0 = glm::length(x0);
    const glm::vec3 toHole = -x0 / r0;
    const float cosT = dot(d, toHole);
    const glm::vec3 perp = toHole - cosT * d;
    const float sinT = glm::length(perp);
    const float b = cosT > 0.0f ? r0 * sinT : r0;
    const float gauge = M / r0 * sinT * cosT;
    float alpha;
    if (cosT > 0.0f)
    {
        const float u = M / b;
        alpha = 2.0f * u * (1.0f + cosT) + gauge + 0.5f * (1.0f + cosT) * (11.780972f * u * u + 42.666668f * u * u * u);
    }
    else
        alpha = 2.0f * M * sinT / (r0 * (1.0f - cosT)) + gauge;
    glm::vec3 bent = d * std::cos(alpha) + perp / sinT * std::sin(alpha);
    if (a != 0.0f)
    {
        const glm::vec3 z(0.0f, 0.0f, 1.0f);
        const glm::vec3 xi = x0 - dot(x0, d) * d;
        const float lam = dot(z, cross(x0, d));
        const float omc = cosT > 0.0f ? dot(perp, perp) / (1.0f + cosT) : 1.0f - cosT;
        const float r2 = r0 * r0;
        const glm::vec3 dxz = cross(d, z), zxx = cross(z, x0);
        const glm::vec3 da = (dxz - dot(dxz, d) * d) * (1.0f / (r2 * omc) - 0.5f / r2)
                           - lam * xi * ((2.0f - cosT) / (r2 * r2 * omc * omc))
                           + (1.0f + cosT) * (zxx - dot(zxx, d) * d) / (r2 * r0);
        bent += 2.0f * M * a * da;
    }
    return glm::normalize(bent);
}

// What a 32-bit float can hold: the model sums a few terms of order one, each good to about
// 6e-8, and the comparison itself rounds the angle once more.
constexpr double kFloatFloor = 1.0e-6;

// The impact parameter is r0 times the angle between d and the direction to the hole, an angle
// of order b / r0 known to a few float ulps (6e-8 each) from the float position and direction
// themselves, so its relative error is that over b / r0, and the bending (about 6 / b rad
// for b >= 8 M) follows it. Any float evaluation, the old series included, carries it.
double FloatInputNoise(double r0, double b)
{
    return 4.0 * 6e-8 * (r0 / b) * (6.0 / b);
}

} // namespace

namespace {

// The spin part of the escape-sphere tail: the first-order frame dragging deflection from the
// escape radius out, WfSpinFirst of Shaders/BlackHole/WeakFieldKerr.hlsli.
DVec3 EscapeSpinTail(double M, double a, const DVec3& x0, const DVec3& d)
{
    const glm::vec3 xf(x0), df(d);
    return DVec3(wf::WfSpinFirst(static_cast<float>(M), static_cast<float>(a), xf, df, wf::WfMakeGeom(xf, df)));
}

} // namespace

// The spin dependent part of the tail beyond the escape sphere, a M / R^2 at leading order, is
// the first-order frame dragging deflection from the escape radius out. Against the double
// precision integrator run to 2e4 M (a and a = 0 from the same start): the true spin tail is
// ref(a) - ref(0); the model leaves out a remainder of the next order in M / R, so it must be a
// small fraction of the tail and shrink faster than the tail itself when R grows.
TEST(WeakFieldKerr, EscapeTailCarriesTheSpinTerm)
{
    std::mt19937 rng(41);
    std::uniform_real_distribution<double> uni(0.0, 1.0);
    double prevRemainder = 0.0;
    for (double R : {60.0, 120.0, 240.0})
    {
        double worstTail = 0.0, worstRem = 0.0;
        for (int i = 0; i < 24; ++i)
        {
            const double b = R * (0.1 + 0.85 * uni(rng));
            const double a = (i % 2 ? -1.0 : 1.0) * (0.3 + 0.698 * uni(rng));
            const Ray ray = MakeRay(rng, R, b, false);
            const DVec3 tail = ReferenceDirection(1.0, a, ray.x0, ray.d) - ReferenceDirection(1.0, 0.0, ray.x0, ray.d);
            const DVec3 rem  = tail - EscapeSpinTail(1.0, a, ray.x0, ray.d);
            worstTail = std::max(worstTail, glm::length(tail));
            worstRem  = std::max(worstRem, glm::length(rem));
        }
        fmt::print("[ spin tail ] R={:.0f} M: spin tail {:.2e}, left after the correction {:.2e}\n", R, worstTail, worstRem);
        EXPECT_LT(worstRem, 0.15 * worstTail) << "R " << R;
        if (prevRemainder > 0.0) EXPECT_LT(worstRem, std::max(0.4 * prevRemainder, kFloatFloor)) << "R " << R;   // next order: ~1/8 per doubling, down to the float floor
        prevRemainder = worstRem;
    }
}

// Without spin the bending is exact: any observer distance, either side of the closest approach,
// from just outside the 8 M limit, all within what float can hold. The old series was off by
// up to 1e-2 rad here.
TEST(WeakFieldKerr, SchwarzschildBendingIsExactAtAnyDistance)
{
    std::mt19937 rng(11);
    double worst = 0.0, worstOld = 0.0;
    for (const double r0 : {9.0, 14.0, 40.0, 300.0, 5000.0})
        for (const double b : {8.0, 9.0, 12.0, 25.0, 60.0})
            for (const bool incoming : {true, false})
            {
                if (b > r0) continue;
                const Ray ray = MakeRay(rng, r0, b, incoming);
                const double err = ModelError(0.0, ray);
                worst = std::max(worst, err);
                EXPECT_LT(err, kFloatFloor + FloatInputNoise(r0, b)) << "r0 " << r0 << " b " << b << (incoming ? " in" : " out");
                const glm::vec3 x0f(ray.x0), df(ray.d);
                const DVec3 ref = ReferenceDirection(1.0, 0.0, DVec3(x0f), glm::normalize(DVec3(df)));
                worstOld = std::max(worstOld, AngleBetween(DVec3(OldSeries(1.0f, 0.0f, x0f, df)), ref));
            }
    EXPECT_GT(worstOld, 1.0e-3) << "the series this replaces is not accurate at b = 8 M";
    RecordProperty("worst_error_rad", std::to_string(worst));
}

// With spin the error of every ray stays under the envelope the automatic radius is built on,
// for both sides of the closest approach, observers from 1.1 b to 300 b, all spins and axes.
TEST(WeakFieldKerr, SpinErrorStaysInsideTheModelEnvelope)
{
    std::mt19937 rng(23);
    std::uniform_real_distribution<double> uni(0.0, 1.0);
    double worstRatio = 0.0;
    for (int i = 0; i < 160; ++i)
    {
        const double b = std::exp(std::log(10.0) + uni(rng) * (std::log(150.0) - std::log(10.0)));
        const double r0 = b * std::exp(std::log(1.05) + uni(rng) * (std::log(300.0) - std::log(1.05)));
        const bool incoming = uni(rng) < 0.5;
        const double a = (uni(rng) < 0.5 ? -1.0 : 1.0) * (i % 3 == 0 ? 0.998 : uni(rng));
        const Ray ray = MakeRay(rng, r0, b, incoming);
        const double err = ModelError(a, ray);
        const double bound = WeakFieldModelError(static_cast<float>(a), static_cast<float>(b), static_cast<float>(r0)) + kFloatFloor + FloatInputNoise(r0, b);
        worstRatio = std::max(worstRatio, err / bound);
        EXPECT_LT(err, bound) << "a " << a << " b " << b << " r0 " << r0 << (incoming ? " in" : " out");
    }
    RecordProperty("worst_error_over_bound", std::to_string(worstRatio));
}

// A ray at or beyond WeakFieldAutoB comes out within the tolerance it was asked for, at the
// pixel sizes of a headset (0.01 degrees) and of a 4K desktop view; and the radius is far
// inside what the old series needed.
TEST(WeakFieldKerr, TheAutomaticRadiusDeliversItsTolerance)
{
    std::mt19937 rng(31);
    const double degrees = kPi / 180.0;
    for (const double pixelDeg : {0.01, 0.05})
        for (const double a : {0.9, -0.998})
        {
            const double tol = 0.25 * pixelDeg * degrees;    // a quarter pixel
            for (const double r0 : {150.0, 400.0, 20000.0})
            {
                const double bMin = WeakFieldAutoB(static_cast<float>(a), static_cast<float>(tol), 0.0f, static_cast<float>(r0));
                ASSERT_GT(bMin, 8.0);
                ASSERT_LT(bMin, r0) << "pixel " << pixelDeg << " r0 " << r0;
                for (const double stretch : {1.0, 1.7})
                    for (const bool incoming : {true, false})
                    {
                        const Ray ray = MakeRay(rng, r0, std::min(bMin * stretch, 0.97 * r0), incoming);
                        EXPECT_LT(ModelError(a, ray), tol + kFloatFloor + FloatInputNoise(r0, ray.b))
                            << "pixel " << pixelDeg << " a " << a << " r0 " << r0 << " b " << ray.b << (incoming ? " in" : " out");
                    }
                if (r0 >= 400.0)
                {
                    // The previous radius: (15 pi |a| / tol)^(1/3) from the omitted spin cubic term.
                    const double bOld = std::cbrt(15.0 * kPi * std::abs(a) / tol);
                    EXPECT_LT(bMin, 0.6 * bOld) << "pixel " << pixelDeg << " a " << a;
                }
            }
        }
}

// Where the old series reached a quarter pixel the new formula is far better; at b = 40 M and
// spin 0.9 the typical error drops by an order of magnitude.
TEST(WeakFieldKerr, TheNewFormulaBeatsTheOldSeriesAtFortyM)
{
    std::mt19937 rng(41);
    std::vector<double> oldErr, newErr;
    for (int i = 0; i < 40; ++i)
    {
        const Ray ray = MakeRay(rng, 400.0, 40.0, true);
        const glm::vec3 x0f(ray.x0), df(ray.d);
        const DVec3 ref = ReferenceDirection(1.0, 0.9, DVec3(x0f), glm::normalize(DVec3(df)));
        oldErr.push_back(AngleBetween(DVec3(OldSeries(1.0f, 0.9f, x0f, df)), ref));
        newErr.push_back(AngleBetween(DVec3(wf::WeakFieldBendKerr(1.0f, 0.9f, x0f, df).dir), ref));
    }
    std::sort(oldErr.begin(), oldErr.end());
    std::sort(newErr.begin(), newErr.end());
    EXPECT_LT(newErr[20], 0.1 * oldErr[20]) << "median old " << oldErr[20] << " new " << newErr[20];
}

// The radius is monotone in the tolerance and the spin, never inside 8 M, and the floor applies.
TEST(WeakFieldKerr, TheAutomaticRadiusIsMonotoneAndFloored)
{
    float previous = 0.0f;
    for (const float tol : {1e-3f, 3e-4f, 1e-4f, 3e-5f, 1e-5f})
    {
        const float b = WeakFieldAutoB(0.9f, tol, 0.0f, 1000.0f);
        EXPECT_GT(b, previous);
        previous = b;
    }
    EXPECT_FLOAT_EQ(WeakFieldAutoB(0.0f, 1.0f, 0.0f, 1000.0f), 8.0f);
    EXPECT_FLOAT_EQ(WeakFieldAutoB(0.0f, 1.0f, 30.0f, 1000.0f), 30.0f);
    EXPECT_GT(WeakFieldAutoB(0.9f, 1e-4f, 0.0f, 50.0f), WeakFieldAutoB(0.9f, 1e-4f, 0.0f, 5000.0f));   // a near observer costs more
    EXPECT_GT(WeakFieldAutoB(0.9f, 1e-4f, 0.0f, 1000.0f), WeakFieldAutoB(0.3f, 1e-4f, 0.0f, 1000.0f));
}
