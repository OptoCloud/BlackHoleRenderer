// TestGpuWeakFieldGate.cpp - the shipped far-field shortcut (WeakFieldDeflectionCore through the
// TEST_WEAKFIELD kernel, reach 0) on camera rays heading away from the hole: the kernel decides as
// the C++ build of the same gate (Shaders/BlackHole/WeakFieldGate.hlsli) and bends as its port, no
// ray whose orbit has B < 8 M is accepted, and every accepted ray is within float (no spin) or the
// model's error envelope (spin) of the double precision integrator (Tests/WeakFieldReference.h).
// fp64 and fp32 builds. Each dispatch is a few hundred rays of a closed form.

#include "GpuHarness.h"
#include "WeakFieldReference.h"

#include "BlackHole/WeakFieldAuto.hlsli"
#include "BlackHole/WeakFieldKerr.hlsli"
#include "BlackHole/WeakFieldGate.hlsli"

#include <fmt/format.h>
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <random>
#include <string>
#include <vector>

using namespace GpuHarness;

namespace {

namespace wf = bhr::wfk;

// See Tests/TestWeakFieldGate.cpp: what float holds for a ray heading out.
constexpr double kFloatFloor = 1.0e-6;

// The kernel and the port take the same float inputs and differ by how each compiler rounds:
// a few float ulps of the order-one terms (Tests/TestGpuWeakField.cpp uses the same bound).
constexpr double kPortDiff = 5.0e-6;

void CheckOutboundGate(bool f32)
{
    std::mt19937_64 rng(77);
    const double M = 1.0;
    struct Case { double r0, b, a; };
    std::vector<Case> cases;
    for (const double r0 : {12.0, 30.0, 100.0, 1000.0, 1.0e4, 1.0e5})
        for (const double a : {0.0, 0.9})
            for (int i = 0; i <= 48; ++i)
            {
                const double b = 0.25 * i;   // 0 .. 12 M
                if (b < 0.9 * r0) cases.push_back({r0, b, a});
            }
    std::vector<In> cam;
    for (const Case& c : cases)
    {
        double ux, uy, uz, ex, ey, ez;
        RandomUnit(rng, ux, uy, uz);
        RandomUnit(rng, ex, ey, ez);
        const double pe = ex * ux + ey * uy + ez * uz;
        ex -= pe * ux; ey -= pe * uy; ez -= pe * uz;
        const double el = std::sqrt(ex * ex + ey * ey + ez * ez);
        const double sT = c.b / c.r0, cT = -std::sqrt(1.0 - sT * sT);   // heading away from the hole
        cam.push_back(CamIn(c.r0 * ux, c.r0 * uy, c.r0 * uz, M, -cT * ux + sT * ex / el, -cT * uy + sT * ey / el,
                            -cT * uz + sT * ez / el, c.a));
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

    int inCone = 0, accepted = 0;
    double worstPort = 0.0, worstRatio = 0.0;
    for (size_t i = 0; i < cases.size(); ++i)
    {
        const Case& c = cases[i];
        const glm::vec3 x0(static_cast<float>(cam[i].v[0][0]), static_cast<float>(cam[i].v[0][1]), static_cast<float>(cam[i].v[0][2]));
        const glm::vec3 d(static_cast<float>(out[i].v[1][0]), static_cast<float>(out[i].v[1][1]), static_cast<float>(out[i].v[1][2]));
        const float af = static_cast<float>(c.a);
        const double kAlpha = out[i].v[0][3];
        const bool kernelOk = kAlpha >= 0.0;
        const std::string where = fmt::format("case {} r0 {} b {} a {}", i, c.r0, c.b, c.a);
        ASSERT_TRUE(kernelOk || kAlpha == -1.0) << "a refusal is -1, an acceptance >= 0: " << kAlpha << " " << where;

        // The orbit's impact parameter, from the photon's own direction, in double.
        const bhr::DVec3 xd(x0), dd = glm::normalize(bhr::DVec3(d));
        const double r = glm::length(xd), s = glm::length(glm::cross(xd / r, dd));
        const double bigB = r * s / std::sqrt(1.0 - 2.0 * M * s * s / r);

        const wf::WfBend port = wf::WeakFieldBendKerr(1.0f, af, x0, d);
        const bool portOk = wf::WfShortcutApplies(1.0f, af, x0, d, 0.0f) && wf::WfBendFinite(port);
        // The float gate knows B to a few ulps of the angle to the hole, about 4 * 6e-8 * r0
        // (Tests/TestWeakFieldGate.cpp). The decisions agree away from that band around 8 M (with
        // spin, away from the band the shifted lens's B can fall in as well).
        const double band = 4.0 * 6e-8 * r + 1e-5;
        if (std::abs(bigB - 8.0) > band && (c.a == 0.0 || std::abs(bigB - 8.0) > 2.0))
            EXPECT_EQ(kernelOk, portOk) << where << " B " << bigB;
        if (bigB < 8.0 - band)
        {
            ++inCone;
            EXPECT_FALSE(kernelOk) << "accepted below 8 M: " << where << " B " << bigB;
        }
        if (!kernelOk) continue;
        ++accepted;

        const glm::vec3 kDir(static_cast<float>(out[i].v[0][0]), static_cast<float>(out[i].v[0][1]), static_cast<float>(out[i].v[0][2]));
        const double diff = bhr::test::AngleBetween(bhr::DVec3(kDir), bhr::DVec3(port.dir));
        worstPort = std::max(worstPort, diff);
        EXPECT_LT(diff, kPortDiff) << where;

        const bhr::test::WeakFieldReferenceResult ref = bhr::test::WeakFieldReferenceDirection(M, c.a, xd, dd);
        EXPECT_TRUE(ref.escaped) << where;
        const double err = bhr::test::AngleBetween(bhr::DVec3(kDir), ref.dir);
        const double bound = kFloatFloor + kPortDiff
            + (c.a == 0.0 ? 0.0 : bhr::WeakFieldModelError(af, static_cast<float>(r * s), static_cast<float>(r)));
        worstRatio = std::max(worstRatio, err / bound);
        EXPECT_LT(err, bound) << "outside the envelope: " << where << " B " << bigB;
    }
    EXPECT_GT(inCone, 100);
    EXPECT_GT(accepted, 50);
    fmt::print("[ {} ] outbound gate: {} rays below 8 M (all traced), {} accepted; kernel vs port worst {:.2e} rad, "
               "worst error / envelope {:.3f}\n", f32 ? "f32 gate" : "gate    ", inCone, accepted, worstPort, worstRatio);
}

} // namespace

TEST(GpuShaders, WeakFieldGateTracesOutboundRaysInsideEightM)
{
    REQUIRE_GPU();
    CheckOutboundGate(false);
}

TEST(GpuShadersF32, WeakFieldGateTracesOutboundRaysInsideEightM)
{
    REQUIRE_GPU();
    CheckOutboundGate(true);
}
