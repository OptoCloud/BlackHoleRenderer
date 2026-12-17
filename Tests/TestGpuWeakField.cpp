// TestGpuWeakField.cpp - the shipped far-field bending (Shaders/BlackHole/WeakFieldKerr.hlsli,
// run through the TEST_WEAKFIELD kernel) against the same source compiled as C++ in float
// (Tests/TestWeakFieldKerr.cpp checks that port against the double precision integrator).
// Device from Tests/GpuHarness.h; every dispatch is a few hundred rays of a closed form.

#include "GpuHarness.h"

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
