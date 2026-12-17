// TestGpuWeakField.cpp - the shipped far-field bending (Shaders/BlackHole/WeakFieldKerr.hlsli,
// run through the TEST_WEAKFIELD kernel) against the same source compiled as C++ in float
// (Tests/TestWeakFieldKerr.cpp checks that port against the double precision integrator).
// Also the escape-sphere tail and the far-field shortcut against the integrator. Device from
// Tests/GpuHarness.h; every dispatch is at most a few hundred rays.

#include "GpuHarness.h"

#include "BlackHole/WeakFieldAuto.hlsli"
#include "BlackHole/WeakFieldKerr.hlsli"
#include "Physics/Geodesic.h"
#include "Physics/KerrSchild.h"

#include <fmt/format.h>
#include <glm/glm.hpp>

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>
#include <random>
#include <vector>

using namespace GpuHarness;

namespace {

double AngleOf(const D4& u, const glm::vec3& v)
{
    const double cx = u[1] * v.z - u[2] * v.y, cy = u[2] * v.x - u[0] * v.z, cz = u[0] * v.y - u[1] * v.x;
    return std::atan2(std::sqrt(cx * cx + cy * cy + cz * cz), u[0] * v.x + u[1] * v.y + u[2] * v.z);
}

// The GPU kernel and the float port take the same inputs and differ only by how each
// compiler rounds the sums: a few float ulps, far under the model's own error.
void CheckKernelMatchesPort(bool f32)
{
    std::mt19937_64 rng(5);
    std::uniform_real_distribution<double> uni(0.0, 1.0);
    const double M = 1.0;
    std::vector<In> cam;
    for (int i = 0; i < 160; ++i)
    {
        const double b = std::exp(std::log(10.0) + uni(rng) * (std::log(200.0) - std::log(10.0)));
        const double r0 = b * std::exp(uni(rng) * std::log(80.0)) * 1.05;
        const double a = (i % 5 == 0 ? 0.0 : (uni(rng) < 0.5 ? -1.0 : 1.0) * (i % 3 == 0 ? 0.998 : uni(rng)));
        double ux, uy, uz;
        RandomUnit(rng, ux, uy, uz);
        double ex, ey, ez;
        RandomUnit(rng, ex, ey, ez);
        const double pe = ex * ux + ey * uy + ez * uz;
        ex -= pe * ux; ey -= pe * uy; ez -= pe * uz;
        const double el = std::sqrt(ex * ex + ey * ey + ez * ez);
        const double sT = std::min(b / r0, 0.999), cT = std::sqrt(1.0 - sT * sT) * (i % 2 == 0 ? 1.0 : -1.0);
        cam.push_back(CamIn(r0 * ux, r0 * uy, r0 * uz, M, -cT * ux + sT * ex / el, -cT * uy + sT * ey / el,
                            -cT * uz + sT * ez / el, a));
    }
    const auto rays = GpuContext::Get().Run(TEST_CAMRAY, cam, f32);
    std::vector<In> in;
    for (size_t i = 0; i < cam.size(); ++i)
    {
        In w;
        w.v[0] = cam[i].v[0];
        w.v[1] = rays[i].v[0];
        w.v[2] = {cam[i].v[1][3], 0, 0, 0};
        in.push_back(w);
    }
    const auto out = GpuContext::Get().Run(TEST_WEAKFIELD, in, f32);
    double worst = 0.0;
    for (size_t i = 0; i < cam.size(); ++i)
    {
        if (out[i].v[0][3] < 0.0) continue;   // the kernel declines rays inside 8 M
        const glm::vec3 x0(static_cast<float>(cam[i].v[0][0]), static_cast<float>(cam[i].v[0][1]), static_cast<float>(cam[i].v[0][2]));
        const glm::vec3 d(static_cast<float>(out[i].v[1][0]), static_cast<float>(out[i].v[1][1]), static_cast<float>(out[i].v[1][2]));
        const bhr::wfk::WfBend port = bhr::wfk::WeakFieldBendKerr(1.0f, static_cast<float>(cam[i].v[1][3]), x0, d);
        const double diff = AngleOf(out[i].v[0], port.dir);
        worst = std::max(worst, diff);
        EXPECT_LT(diff, 5e-6) << "case " << i << " a " << cam[i].v[1][3] << " r0 " << glm::length(x0);
    }
    fmt::print("[ {} ] kernel vs C++ port: worst {:.2e} rad\n", f32 ? "f32 weak" : "weak    ", worst);
}

} // namespace

TEST(GpuShaders, WeakFieldKernelMatchesTheCppPort)
{
    REQUIRE_GPU();
    CheckKernelMatchesPort(false);
}

TEST(GpuShadersF32, WeakFieldKernelMatchesTheCppPort)
{
    REQUIRE_GPU();
    CheckKernelMatchesPort(true);
}

// How well the GPU integrator's escape direction (the reference of WeakFieldShortcutMatchesIntegrator)
// agrees with the double precision CPU integrator run to a sphere 40 times larger, both followed by
// the first-order Schwarzschild tail. It bounds what the shortcut test can resolve.
TEST(GpuShaders, EscapeDirectionReferenceAccuracy)
{
    REQUIRE_GPU();
    using namespace bhr;
    using namespace bhr::physics;
    std::mt19937_64 rng(9);
    const double M = 1.0;
    struct Case { double D, b, a; };
    std::vector<Case> cases;
    for (double D : {2000.0, 20000.0})
        for (double b : {60.0, 250.0, 600.0})
            for (double a : {0.0, 0.9, -0.6}) cases.push_back({D, b, a});
    std::vector<In> cam;
    for (const Case& c : cases)
    {
        double ux, uy, uz, ex, ey, ez;
        RandomUnit(rng, ux, uy, uz);
        RandomUnit(rng, ex, ey, ez);
        const double pe = ex * ux + ey * uy + ez * uz;
        ex -= pe * ux; ey -= pe * uy; ez -= pe * uz;
        const double el = std::sqrt(ex * ex + ey * ey + ez * ez), sT = c.b / c.D, cT = std::sqrt(1.0 - sT * sT);
        cam.push_back(CamIn(c.D * ux, c.D * uy, c.D * uz, M, -cT * ux + sT * ex / el, -cT * uy + sT * ey / el,
                            -cT * uz + sT * ez / el, c.a));
    }
    const auto rays = GpuContext::Get().Run(TEST_CAMRAY, cam);
    for (const double D : {2000.0, 20000.0})
    {
        std::vector<In> part;
        std::vector<size_t> idx;
        for (size_t i = 0; i < cases.size(); ++i)
        {
            if (cases[i].D != D) continue;
            In c;
            c.v[0] = cam[i].v[0];
            c.v[1] = rays[i].v[0];
            c.v[2] = {cases[i].a, Horizon(M, cases[i].a), D * 1.0000001, 0.5};
            c.v[3] = {40000.0, 0, 0, 0};
            part.push_back(c);
            idx.push_back(i);
        }
        const auto out = GpuContext::Get().Run(TEST_INTEGRATE, part);
        for (size_t k = 0; k < idx.size(); ++k)
        {
            const Case& c = cases[idx[k]];
            const In& ci = cam[idx[k]];
            const glm::dvec3 x0(ci.v[0][0], ci.v[0][1], ci.v[0][2]);
            const TVec4<double> p(rays[idx[k]].v[0][0], rays[idx[k]].v[0][1], rays[idx[k]].v[0][2], rays[idx[k]].v[0][3]);
            IntegratorConfig cfg;
            cfg.rEscape = 40.0 * D;
            cfg.maxSteps = 400000;
            cfg.relTol = 1e-11;
            cfg.absTol = 1e-13;
            cfg.nullTol = 1e-9;
            const IntegrationResult res = Integrate(MakeState(x0, p), M, c.a, cfg);
            ASSERT_EQ(res.outcome, Outcome::Escaped);
            const TVec4<double> v = Raise<double>(InverseMetric<double>(PosOf(res.state), M, c.a), res.state.p);
            glm::dvec3 dir(v[1], v[2], v[3]);
            dir /= glm::length(dir);
            const glm::dvec3 pos = PosOf(res.state);
            const double r = glm::length(pos);
            const glm::dvec3 nr = pos / r;
            const double psi = std::acos(std::clamp(glm::dot(dir, nr), -1.0, 1.0));
            const double delta = (M / r) * (2.0 * std::tan(0.5 * psi) - std::sin(psi) * std::cos(psi));
            glm::dvec3 perp = -nr - glm::dot(-nr, dir) * dir;
            const double pl = glm::length(perp);
            if (pl > 1e-300) dir = dir * std::cos(delta) + perp / pl * std::sin(delta);
            const glm::dvec3 g(out[k].v[1][0], out[k].v[1][1], out[k].v[1][2]);
            const double err = std::atan2(glm::length(glm::cross(g, dir)), glm::dot(g, dir));
            fmt::print("[ ref acc ] D={:6.0f} b={:5.0f} a={:4.1f}: GPU integrator vs CPU integrator {:.2e} rad\n", D, c.b, c.a, err);
        }
    }
}

// ---- The escape-sphere tail (Shaders/BlackHole/GeodesicKS.hlsl, IntegrateKS) ----
// The sky direction of an escaped ray must not depend on where the integration stops: the bending
// left beyond the escape sphere is added in closed form, the Schwarzschild part at first order in
// M / R and the frame dragging part at first order in M a / R^2 (WfSpinFirst, WeakFieldKerr.hlsli).
// Each ray is traced to R = 60 M and to R = 6000 M; the two exit directions must agree.

namespace {

// Angle between two directions (any lengths), in radians.
double AngleBetween(const D4& p, const D4& q)
{
    const double cx = p[1] * q[2] - p[2] * q[1], cy = p[2] * q[0] - p[0] * q[2], cz = p[0] * q[1] - p[1] * q[0];
    const double dt = p[0] * q[0] + p[1] * q[1] + p[2] * q[2];
    return std::atan2(std::sqrt(cx * cx + cy * cy + cz * cz), dt);
}

struct Case
{
    double x, y, z, dx, dy, dz, a;
};

// Exit directions at R = 60 M and R = 6000 M for each camera start (all rays must escape).
struct Exits
{
    std::vector<D4> atR, atInf, infRef;
};

Exits TraceExits(const std::vector<Case>& cases, double M, bool f32)
{
    std::vector<In> cam;
    for (const Case& c : cases)
    {
        const double l = std::sqrt(c.dx * c.dx + c.dy * c.dy + c.dz * c.dz);
        cam.push_back(CamIn(c.x, c.y, c.z, M, (float) (c.dx / l), (float) (c.dy / l), (float) (c.dz / l), c.a));
    }
    const auto rays = GpuContext::Get().Run(TEST_CAMRAY, cam, f32);
    std::vector<In> in;
    for (double R : {60.0, 6000.0})
        for (size_t i = 0; i < cam.size(); ++i)
        {
            const double a = cam[i].v[1][3];
            In c;
            c.v[0] = cam[i].v[0];
            c.v[1] = rays[i].v[0];
            c.v[2] = {a, Horizon(M, a), R, 0.5};
            c.v[3] = {40000.0, 0, 0, 0};
            in.push_back(c);
        }
    const auto out = GpuContext::Get().Run(TEST_INTEGRATE, in, f32);
    // The fp64 trace of the same rays to R = 6000 M: the fp32 exit direction must match it.
    const auto ref = f32 ? GpuContext::Get().Run(TEST_INTEGRATE, in) : out;
    const size_t n = cam.size();
    Exits e;
    for (size_t i = 0; i < n; ++i)
    {
        EXPECT_EQ(static_cast<int>(out[i].v[0][0]), KS_ESCAPED) << "case " << i;
        EXPECT_EQ(static_cast<int>(out[n + i].v[0][0]), KS_ESCAPED) << "case " << i;
        e.atR.push_back(out[i].v[1]);
        e.atInf.push_back(out[n + i].v[1]);
        e.infRef.push_back(ref[n + i].v[1]);
    }
    return e;
}

const std::vector<Case>& Cases()
{
    static const std::vector<Case> cases = {
        {-40, 30, 0, 1, 0, 0, 0.0}, {-40, 30, 0, 1, 0, 0, 0.9}, {-40, -30, 5, 1, 0, 0, 0.9},
        {20, 25, 10, 0, 1, 0.2, 0.0}, {-45, 12, 0, 1, 0, 0, 0.5}, {30, 0, 40, 0.3, 1, 0, -0.9}};
    return cases;
}

// Impact parameter of the straight line through the camera start.
double ImpactOf(const Case& c)
{
    const double l = std::sqrt(c.dx * c.dx + c.dy * c.dy + c.dz * c.dz);
    const double along = (c.x * c.dx + c.y * c.dy + c.z * c.dz) / l;
    return std::sqrt(std::max(c.x * c.x + c.y * c.y + c.z * c.z - along * along, 0.0));
}

// f32: the single-precision build (preview / VR); it must also match fp64 at R = 6000 M.
void CheckEscapeDirection(bool f32)
{
    const double M = 1.0;
    const Exits e = TraceExits(Cases(), M, f32);
    for (size_t i = 0; i < Cases().size(); ++i)
    {
        const Case& c = Cases()[i];
        const double diff = AngleBetween(e.atR[i], e.atInf[i]);
        // Size of the first-order remainder at R = 60 M for this ray (straight-line estimate).
        const double b = ImpactOf(c);
        const double sn = b / 60.0, cs = std::sqrt(1.0 - sn * sn);
        const double first = (M / 60.0) * (2.0 * (1.0 - cs) / sn - sn * cs);
        const double vsRef = AngleBetween(e.atInf[i], e.infRef[i]);
        fmt::print("[ {} ] b={:.1f} M a={:+.1f}: exit directions at R=60 and R=6000 differ by {:.2e} rad (uncorrected remainder {:.2e}), vs fp64 {:.2e}\n",
                    f32 ? "f32 esc  " : "escape  ", b, c.a, diff, first, vsRef);
        EXPECT_LT(diff, 2.5e-4) << "case " << i;
        EXPECT_LT(diff, 0.25 * first) << "case " << i;
        EXPECT_LT(vsRef, 1e-5) << "case " << i;
    }
}

// The spin part of the tail on its own. A ray with spin a and the same start with a = 0 share
// the Schwarzschild tail (and its second order remainder, which hides the spin in the test
// above); the difference of their R = 60 -> 6000 exit changes is the frame dragging tail, of
// size up to about 2 M |a| / R^2 (the leading term, a geometry factor of order one). Without
// the spin term in the escape correction all of it is left; with it, what remains is the next
// order, M^2 a / R^3 with a factor of order ten (WeakFieldKerr.EscapeTailCarriesTheSpinTerm
// measures 3% of the tail at R = 60 M against the double reference), plus the fp32 build's
// rounding of the trace (the 1e-5 of the check above).
void CheckSpinTail(bool f32)
{
    const double M = 1.0;
    std::vector<Case> cases;
    for (const Case& c : Cases())
        if (c.a != 0.0)
        {
            cases.push_back(c);
            Case z = c;
            z.a = 0.0;
            cases.push_back(z);
        }
    const Exits e = TraceExits(cases, M, f32);
    for (size_t i = 0; i < cases.size(); i += 2)
    {
        const double b = ImpactOf(cases[i]);
        double d2 = 0.0;
        for (int k = 1; k < 4; ++k)
        {
            const double ta = e.atR[i][k] - e.atInf[i][k], t0 = e.atR[i + 1][k] - e.atInf[i + 1][k];
            d2 += (ta - t0) * (ta - t0);
        }
        const double spinPart = std::sqrt(d2);
        const double scale = 2.0 * M * std::abs(cases[i].a) / (60.0 * 60.0);
        fmt::print("[ {} ] b={:.1f} M a={:+.1f}: spin part of the tail left at R=60: {:.2e} rad (the tail itself is up to {:.2e})\n",
                    f32 ? "f32 spin " : "spin tail", b, cases[i].a, spinPart, scale);
        EXPECT_LT(spinPart, 0.1 * scale + (f32 ? 2e-5 : 0.0)) << "case " << i / 2;
    }
}

} // namespace

TEST(GpuShaders, EscapeDirectionIsIndependentOfTheEscapeRadius)
{
    REQUIRE_GPU();
    CheckEscapeDirection(false);
}

TEST(GpuShaders, EscapeTailCarriesTheSpin)
{
    REQUIRE_GPU();
    CheckSpinTail(false);
}

// The escaped ray's sky direction in fp32: independent of the escape radius, and the same
// as fp64's.
TEST(GpuShadersF32, EscapeDirectionIsIndependentOfTheEscapeRadius)
{
    REQUIRE_GPU();
    CheckEscapeDirection(true);
}

TEST(GpuShadersF32, EscapeTailCarriesTheSpin)
{
    REQUIRE_GPU();
    CheckSpinTail(true);
}

// ---- The far-field shortcut (Shaders/BlackHole/WeakField.hlsl) against the integrator ----

// The closed-form shortcut, started from the photon's own coordinate velocity
// (so the infalling observer's aberration is in it), against the full integrator.
// Its error must stay inside the envelope WeakFieldAutoB inverts (WeakFieldModelError).
// f32: the shortcut in the single-precision build from an fp32 camera ray (what the VR /
// preview split in GenerateSamples does), still against the fp64 integrator, within the
// same budgets.

namespace {

void CheckWeakFieldShortcut(bool f32)
{
    const double M = 1.0;
    struct Case { double D, b, a, tilt, back; };
    std::vector<Case> cases;
    for (double D : {300.0, 2000.0, 20000.0})
        for (double a : {0.0, 0.9, -0.6})
            for (double b : {16.0, 22.0, 30.0, 60.0, 120.0, 250.0, 600.0, 1500.0})
            {
                if (b > 0.5 * D) continue;
                cases.push_back({D, b, a, 0.0, 0.0});
                cases.push_back({D, b, a, 0.7, 0.0});        // out of the equatorial plane
                cases.push_back({D, b, a, 1.45, 0.0});       // over the pole (the spin axis)
            }
    for (double a : {0.9, -0.9})                              // a near camera, where the textbook
        for (double b : {40.0, 80.0})                         // infinite-distance term is off by a / r0^2
        {
            cases.push_back({100.0, b, a, 0.0, 0.0});
            cases.push_back({100.0, b, a, 1.0, 0.0});
        }
    for (double D : {300.0, 20000.0})
        cases.push_back({D, 0.0, 0.9, 0.3, 1.0});            // heading away from the hole
    std::vector<In> cam;
    for (const Case& c : cases)
    {
        // Camera on -x looking past the hole at impact parameter b, the offset tilted
        // by `tilt` out of the plane; `back` turns the ray to point away and sideways.
        double dx = c.D, dy = c.b * std::cos(c.tilt), dz = c.b * std::sin(c.tilt);
        if (c.back > 0.0) { dx = -c.D; dy = 0.6 * c.D; dz = 0.3 * c.D; }
        const double l = std::sqrt(dx * dx + dy * dy + dz * dz);
        cam.push_back(CamIn(-c.D, 0.0, 0.0, M, (float) (dx / l), (float) (dy / l), (float) (dz / l), c.a));
    }
    const auto rays = GpuContext::Get().Run(TEST_CAMRAY, cam);
    const auto raysShortcut = f32 ? GpuContext::Get().Run(TEST_CAMRAY, cam, true) : rays;
    // The integrator is stopped where the camera is, and its closed-form tail is first order in M / R.
    // At D = 100 that (M / D)^2 remainder (1e-4) would hide the finite-distance spin term of the
    // shortcut (a / r0^2, 9e-5), so those rays are traced out to 6000 M instead (remainder 3e-8).
    auto refRadius = [](double D) { return D < 150.0 ? 6000.0 : D * 1.0000001; };
    std::vector<In> wf, integ;
    for (size_t i = 0; i < cam.size(); ++i)
    {
        const double a = cam[i].v[1][3];
        In w;
        w.v[0] = cam[i].v[0];
        w.v[1] = raysShortcut[i].v[0];
        w.v[2] = {a, 0, 0, 0};
        wf.push_back(w);
        In c;
        c.v[0] = cam[i].v[0];
        c.v[1] = rays[i].v[0];
        c.v[2] = {a, Horizon(M, a), refRadius(cases[i].D), 0.5};
        c.v[3] = {40000.0, 0, 0, 0};
        integ.push_back(c);
    }
    const auto shortcut = GpuContext::Get().Run(TEST_WEAKFIELD, wf, f32);
    // One dispatch per distance keeps each under the GPU watchdog.
    std::vector<Out> out(integ.size());
    for (double D : {100.0, 300.0, 2000.0, 20000.0})
    {
        std::vector<In> part; std::vector<size_t> idx;
        for (size_t i = 0; i < integ.size(); ++i)
            if (cases[i].D == D) { part.push_back(integ[i]); idx.push_back(i); }
        const auto o = GpuContext::Get().Run(TEST_INTEGRATE, part);
        for (size_t k = 0; k < idx.size(); ++k) out[idx[k]] = o[k];
    }

    for (size_t i = 0; i < cases.size(); ++i)
    {
        const Case& c = cases[i];
        ASSERT_EQ(static_cast<int>(out[i].v[0][0]), KS_ESCAPED) << "case " << i;
        const double err = AngleBetween(shortcut[i].v[0], out[i].v[1]);
        const double bend = AngleBetween(shortcut[i].v[1], out[i].v[1]);
        const double bTrue = c.D * c.b / std::hypot(c.D, c.b);   // the closest approach of the aimed line
        const double modelErr = c.b > 0.0 ? bhr::WeakFieldModelError(static_cast<float>(c.a), static_cast<float>(bTrue), static_cast<float>(c.D)) : 0.0;
        fmt::print("[ {} ] D={:6.0f} b={:6.1f} a={:.1f} tilt={:.1f}{}: bend {:.3e}, shortcut error {:.2e} (model envelope {:.1e})\n",
                    f32 ? "f32 weak" : "weak    ", c.D, c.b, c.a, c.tilt, c.back > 0.0 ? " away" : "", bend, err, modelErr);
        // Budget: the model envelope at the ray's true closest approach, the integrator's (M / D)^2
        // tail (it agrees with the CPU one to 1e-7: EscapeDirectionReferenceAccuracy), and float
        // rounding: 24 ulp of 1 (2^-24) for the float direction in, about 20 roundings of the three
        // Schwarzschild evaluations and spin terms, and the float vector out (measured: 16), plus
        // the aimed line moving by D times the direction's rounding: 6e-8 (D / b) (4 M / b).
        // At D = 100 the reference runs out to 6000 M (above), so the budget there is the envelope
        // plus rounding: measured errors are 6e-7 .. 2.5e-5, and dropping the finite-distance a / r0^2
        // term (about 9e-5) or flipping the spin's sign fails at b = 80 (envelope 1.5e-5).
        const double rounding = 24.0 * std::ldexp(1.0, -24) + 1.5 * 6e-8 * (c.D / c.b) * (4.0 * M / c.b + 1e-3);
        if (c.back > 0.0)
            EXPECT_LT(err, 1e-5) << "case " << i;
        else
            EXPECT_LT(err, modelErr + 2.0 * (M * M) / (refRadius(c.D) * refRadius(c.D)) + rounding) << "case " << i;
    }
}

} // namespace

TEST(GpuShaders, WeakFieldShortcutMatchesIntegrator)
{
    REQUIRE_GPU();
    CheckWeakFieldShortcut(false);
}

// The VR / preview far-field shortcut (fp32) against the fp64 integrator.
TEST(GpuShadersF32, WeakFieldShortcutMatchesIntegrator)
{
    REQUIRE_GPU();
    CheckWeakFieldShortcut(true);
}
