// The gate of the far-field shortcut (Shaders/BlackHole/WeakFieldGate.hlsli, the source the GPU runs,
// compiled here in float) on rays heading away from the hole, against the double precision geodesic
// integrator (Source/Physics/Geodesic.cpp, through Tests/WeakFieldReference.h). For such a ray the straight-line closest approach is the
// camera distance, so only the orbit's own impact parameter B can say whether the closed form
// (exact for B >= 8 M) applies: a camera looking away from the hole sends rays with any B.

#include <gtest/gtest.h>
#include <fmt/core.h>

#include "BlackHole/WeakFieldAuto.hlsli"
#include "BlackHole/WeakFieldKerr.hlsli"
#include "BlackHole/WeakFieldGate.hlsli"
#include "WeakFieldReference.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>
#include <string>
#include <vector>

using namespace bhr;
using namespace bhr::physics;
namespace wf = bhr::wfk;

namespace {

constexpr double kPi = 3.14159265358979323846;

// A camera at r0 looking away from the hole: the ray's straight line passed the hole at b behind it.
struct Ray
{
    glm::vec3 x0, d;     // float, as the shader gets them
    double    r0 = 0.0, b = 0.0;
    double    bigB = 0.0;   // the orbit's impact parameter from the float inputs, in double
};

Ray MakeOutbound(std::mt19937& rng, double r0, double b)
{
    std::normal_distribution<double> n01;
    DVec3 n = glm::normalize(DVec3(n01(rng), n01(rng), n01(rng)));
    DVec3 e(n01(rng), n01(rng), n01(rng));
    e = glm::normalize(e - glm::dot(e, n) * n);
    const double sT = b / r0, cT = -std::sqrt(1.0 - sT * sT);
    Ray r;
    r.x0 = glm::vec3(r0 * n);
    r.d = glm::vec3(cT * (-n) + sT * e);
    r.r0 = r0;
    r.b = b;
    const DVec3 x(r.x0), d = glm::normalize(DVec3(r.d));
    const double rr = glm::length(x), s = glm::length(glm::cross(x / rr, d));
    r.bigB = rr * s / std::sqrt(1.0 - 2.0 * s * s / rr);
    return r;
}

// What a 32-bit float can hold (Tests/TestWeakFieldKerr.cpp): a few terms of order one, each good to
// about 6e-8, and one more rounding in the comparison. For a ray heading out the bending still ahead
// is about 2 M sin T / r0, so the input noise that matters for rays heading in (the angle to the hole
// relative to b / r0) is a further 1e-7 M / r0 here and below this floor.
constexpr double kFloatFloor = 1.0e-6;

// The float gate knows B only as well as the float inputs give the angle to the hole: a few ulps
// (6e-8 each) of an angle of order B / r0, so B itself to about 4 * 6e-8 * r0 (0.024 M at 1e5 M).
// A ray that close to the limit may fall on either side.
double BRounding(double r0)
{
    return 4.0 * 6e-8 * r0;
}

double Error(double a, const Ray& ray, const glm::vec3& modelDir)
{
    const test::WeakFieldReferenceResult ref = test::WeakFieldReferenceDirection(1.0, a, DVec3(ray.x0), glm::normalize(DVec3(ray.d)));
    EXPECT_TRUE(ref.escaped);
    return test::AngleBetween(DVec3(modelDir), ref.dir);
}

// The gate before this fix: the closest approach of a ray heading out was taken as r0, and a NaN
// deflection was refused only because the caller compared alpha >= 0.
bool OldGateAccepts(float a, const Ray& ray, wf::WfBend& out)
{
    if (!(ray.r0 >= 8.0)) return false;
    out = wf::WeakFieldBendKerr(1.0f, a, ray.x0, ray.d);
    return out.alpha >= 0.0f;
}

} // namespace

// Over a grid of rays heading away from the hole, B from 0 to 12 M (the cone sin T < 8 M / r0 and
// beyond it), cameras from 12 M to 1e5 M, spin 0, 0.9, -0.998: no ray with B < 8 M is accepted, rays
// clearly above the limit are, and every accepted ray is within what float holds (no spin) or the
// model's error envelope (spin). The gate before the fix is measured on the same rays.
TEST(WeakFieldGate, OutboundRaysInsideEightMAreTraced)
{
    std::mt19937 rng(57);
    std::vector<double> bs;
    for (int i = 0; i <= 32; ++i) bs.push_back(0.25 * i);
    for (double b : {0.05, 5.2, 7.9, 8.1, 8.5, 9.0, 10.0, 12.0}) bs.push_back(b);
    double oldWorstAll = 0.0;
    fmt::print("[ gate ] r0 (M) | cone rays | old: accepted, worst error (rad) | new: accepted in cone, worst error of all accepted (rad)\n");
    for (const double r0 : {12.0, 30.0, 100.0, 1000.0, 1.0e4, 1.0e5})
    {
        int cone = 0, oldAcc = 0, newAccCone = 0;
        double oldWorst = 0.0, newWorst = 0.0;
        for (const double a : {0.0, 0.9, -0.998})
            for (const double b : bs)
            {
                if (b >= 0.9 * r0) continue;
                const Ray ray = MakeOutbound(rng, r0, b);
                const float af = static_cast<float>(a);
                const bool inCone = ray.bigB < wf::kWfMinB - BRounding(r0);
                cone += inCone ? 1 : 0;

                wf::WfBend oldBend{};
                const bool oldOk = OldGateAccepts(af, ray, oldBend);
                const wf::WfBend bend = wf::WeakFieldBendKerr(1.0f, af, ray.x0, ray.d);
                const bool newOk = wf::WfShortcutApplies(1.0f, af, ray.x0, ray.d, 0.0f) && wf::WfBendFinite(bend);
                if (!oldOk && !newOk) continue;

                const double err = Error(a, ray, newOk ? bend.dir : oldBend.dir);
                if (oldOk && inCone)
                {
                    ++oldAcc;
                    oldWorst = std::max(oldWorst, err);
                }
                const std::string where = fmt::format("r0 {} b {} B {:.4f} a {}", r0, b, ray.bigB, a);
                if (inCone)
                {
                    newAccCone += newOk ? 1 : 0;
                    EXPECT_FALSE(newOk) << "accepted below 8 M: " << where;
                }
                // Clearly above the limit for the lens and the shifted lens (shift up to 4/3 |a|, and B
                // exceeds b by up to 10 percent at r0 = 12 M): the shortcut must take the ray.
                if (ray.bigB >= 1.1 * (8.0 + 4.0 / 3.0 * std::abs(a)))
                    EXPECT_TRUE(newOk) << "refused: " << where;
                if (newOk)
                {
                    const double bound = kFloatFloor
                        + (a == 0.0 ? 0.0 : WeakFieldModelError(af, static_cast<float>(b), static_cast<float>(r0)));
                    newWorst = std::max(newWorst, err);
                    EXPECT_LT(err, bound) << where;
                }
            }
        oldWorstAll = std::max(oldWorstAll, oldWorst);
        fmt::print("[ gate ] {:>7.0f} | {:>4d} | {:>4d}, {:.2e} | {:>2d}, {:.2e}\n", r0, cone, oldAcc, oldWorst, newAccCone, newWorst);
    }
    // The grid reaches the cases the old gate got wrong, so it can tell the two apart.
    EXPECT_GT(oldWorstAll, 1.0e-2);
    RecordProperty("old_gate_worst_rad", std::to_string(oldWorstAll));
}

// The automatic radius (WeakFieldAutoB) is a distance for the straight line; a ray heading out is
// accepted once the camera is beyond it, whatever its own b. Those rays keep the tolerance the radius
// was asked for: a quarter pixel at headset (0.01 deg) and 4K desktop (0.05 deg) pixel sizes.
TEST(WeakFieldGate, OutboundRaysBeyondTheReachKeepTheirTolerance)
{
    std::mt19937 rng(61);
    const double degrees = kPi / 180.0;
    double worstRatio = 0.0;
    int accepted = 0;
    for (const double pixelDeg : {0.01, 0.05})
        for (const double a : {0.9, -0.998, 0.0})
        {
            const double tol = 0.25 * pixelDeg * degrees;
            for (const double r0 : {150.0, 400.0, 20000.0})
            {
                const float reach = WeakFieldAutoB(static_cast<float>(a), static_cast<float>(tol), 0.0f, static_cast<float>(r0));
                if (!(r0 > reach)) continue;
                for (const double b : {0.5, 3.0, 6.0, 8.5, 10.0, 12.0, 20.0, 0.5 * reach, 0.9 * reach})
                {
                    if (b >= 0.9 * r0) continue;
                    const Ray ray = MakeOutbound(rng, r0, b);
                    const float af = static_cast<float>(a);
                    if (!wf::WfShortcutApplies(1.0f, af, ray.x0, ray.d, reach)) continue;
                    const wf::WfBend bend = wf::WeakFieldBendKerr(1.0f, af, ray.x0, ray.d);
                    ASSERT_TRUE(wf::WfBendFinite(bend));
                    ++accepted;
                    const double err = Error(a, ray, bend.dir);
                    worstRatio = std::max(worstRatio, err / (tol + kFloatFloor));
                    EXPECT_LT(err, tol + kFloatFloor) << "pixel " << pixelDeg << " a " << a << " r0 " << r0 << " b " << b;
                }
            }
        }
    EXPECT_GT(accepted, 50);
    fmt::print("[ gate ] outbound rays beyond the reach: {} accepted, worst error / tolerance {:.3f}\n", accepted, worstRatio);
}

// The NaN and degenerate inputs the gate must refuse without relying on a NaN compare downstream.
TEST(WeakFieldGate, RefusesNonFiniteAndDegenerateInput)
{
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    EXPECT_FALSE(wf::WfFinite(nan));
    EXPECT_FALSE(wf::WfFinite(inf));
    EXPECT_FALSE(wf::WfFinite(-inf));
    EXPECT_TRUE(wf::WfFinite(3.0e38f));
    EXPECT_TRUE(wf::WfFinite(-1.0e-40f));
    const glm::vec3 away(0.0f, 0.0f, 1.0f), x0(0.0f, 0.0f, 500.0f);
    EXPECT_FALSE(wf::WfShortcutApplies(1.0f, 0.0f, x0, away, 0.0f)) << "a radial ray has B = 0";
    EXPECT_FALSE(wf::WfShortcutApplies(1.0f, 0.0f, glm::vec3(nan, 0.0f, 500.0f), away, 0.0f));
    EXPECT_FALSE(wf::WfShortcutApplies(1.0f, 0.0f, x0, glm::vec3(nan, 0.0f, 1.0f), 0.0f));
    EXPECT_FALSE(wf::WfShortcutApplies(1.0f, 0.0f, x0, glm::vec3(1.0f, 0.0f, 0.0f), nan));
    EXPECT_TRUE(wf::WfShortcutApplies(1.0f, 0.0f, x0, glm::vec3(1.0f, 0.0f, 0.0f), 0.0f)) << "B = 500 M across";
    wf::WfBend bad{glm::vec3(0.0f, nan, 0.0f), 0.1f};
    EXPECT_FALSE(wf::WfBendFinite(bad));
}
