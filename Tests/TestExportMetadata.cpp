// The observer / forces / time metadata of saved EXR files (App/ExportMetadata.h): the hovering
// observer's proper acceleration against closed forms, the camera observer against the
// renderer's rule, and the JSON blocks. CPU only.

#include "App/ExportMetadata.h"
#include "App/Timeline.h"
#include "BlackHole/BlackHoleParams.h"
#include "Physics/KerrSchild.h"
#include "Physics/Ship.h"
#include "Physics/Tetrad.h"
#include "View/Camera.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cmath>

using namespace bhr;

namespace {

// Central differences with a step of 1e-5 r: truncation error ~1e-10 relative, rounding
// ~1e-16 / 1e-5 = 1e-11; 1e-7 leaves room for both.
constexpr double kRel = 1e-7;

double SchwarzschildHover(double M, double r) { return M / (r * r * std::sqrt(1.0 - 2.0 * M / r)); }

// On the spin axis Sigma = A^(1/2) = r^2 + a^2: alpha^2 = Delta / (r^2 + a^2), g^rr = Delta / (r^2 + a^2).
double KerrAxisHover(double M, double a, double r)
{
    const double ra = r * r + a * a, delta = r * r - 2.0 * M * r + a * a;
    return std::sqrt(delta / ra) * 0.5 * ((2.0 * r - 2.0 * M) / delta - 2.0 * r / ra);
}

} // namespace

TEST(ExportMetadata, HoverGravityMatchesSchwarzschild)
{
    for (const DVec3 rel : {DVec3(10.0, 0.0, 0.0), DVec3(0.0, -4.0, 3.0), DVec3(2.0, 2.0, 2.5), DVec3(0.0, 0.0, 50.0)})
    {
        const double r = glm::length(rel);
        const HoverGravity h = HoverAcceleration(rel, 1.0, 0.0);
        ASSERT_TRUE(h.valid);
        EXPECT_NEAR(h.magnitude, SchwarzschildHover(1.0, r), kRel * SchwarzschildHover(1.0, r)) << r;
        EXPECT_NEAR(glm::dot(h.direction, rel / r), 1.0, 1e-9);  // straight away from the hole
    }
    // Mass scales it: a = M / r^2 / sqrt(...), with r in the same units.
    const HoverGravity h2 = HoverAcceleration(DVec3(20.0, 0.0, 0.0), 2.0, 0.0);
    EXPECT_NEAR(h2.magnitude, SchwarzschildHover(2.0, 20.0), kRel * SchwarzschildHover(2.0, 20.0));
}

TEST(ExportMetadata, HoverGravityMatchesKerrOnTheAxis)
{
    for (const double r : {2.5, 4.0, 12.0})
    {
        const HoverGravity h = HoverAcceleration(DVec3(0.0, 0.0, r), 1.0, 0.9);
        ASSERT_TRUE(h.valid);
        EXPECT_NEAR(h.magnitude, KerrAxisHover(1.0, 0.9, r), kRel * KerrAxisHover(1.0, 0.9, r)) << r;
        EXPECT_NEAR(h.direction.z, 1.0, 1e-9);
    }
}

TEST(ExportMetadata, NothingHoversInsideTheHorizon)
{
    EXPECT_FALSE(HoverAcceleration(DVec3(1.5, 0.0, 0.0), 1.0, 0.0).valid);
    EXPECT_FALSE(HoverAcceleration(DVec3(0.0, 0.0, 1.2), 1.0, 0.9).valid);
}

TEST(ExportMetadata, CameraObserverFollowsTheRenderersRule)
{
    BlackHoleParams p;
    p.mass = 1.0;
    p.spin = 0.7;
    const DVec3 rel(9.0, -3.0, 4.0);
    const DMat4 g = physics::Metric<double>(rel, p.mass, p.spin);

    p.cameraHover = 0.0f;  // the Kerr-Schild slice normal
    const DVec4 uN = CameraObserver(rel, p);
    const DVec4 zamo = physics::ZamoObserver<double>(rel, p.mass, p.spin);
    for (int i = 0; i < 4; ++i) EXPECT_NEAR(uN[i], zamo[i], 1e-12);

    p.cameraHover = 1.0f;  // the hovering observer
    const DVec4 uH = CameraObserver(rel, p);
    const DVec4 hov = physics::ShipHoverObserver(rel, p.mass, p.spin);
    for (int i = 0; i < 4; ++i) EXPECT_NEAR(uH[i], hov[i], 1e-12);
    EXPECT_NEAR(physics::Dot<double>(g, uH, uH), -1.0, 1e-12);

    // A supplied 4-velocity at full blend: its spatial part is kept, u^t completes it.
    p.cameraVel = DVec4(1.0, 0.3, 0.1, 0.0);
    p.cameraVelocityBlend = 1.0f;
    const DVec4 uV = CameraObserver(rel, p);
    EXPECT_DOUBLE_EQ(uV[1], 0.3);
    EXPECT_DOUBLE_EQ(uV[2], 0.1);
    EXPECT_NEAR(physics::Dot<double>(g, uV, uV), -1.0, 1e-12);
}

TEST(ExportMetadata, BlocksCarrySpeedForcesAndTime)
{
    BlackHoleParams p;
    p.mass = 1.0;
    p.spin = 0.0;
    p.cameraHover = 1.0f;
    Camera cam;
    cam.SetLook(DVec3(0.0, 0.0, 30.0), 0.0, 0.0);   // free-fly eye (an orbit camera ignores SetPosition)
    TimelineTelemetry tm;
    tm.properAccel_g = 2.5;
    tm.tidal_g = 0.1;
    const nlohmann::json j = ObserverMetadata(cam, p, nullptr, &tm, 12.5);
    EXPECT_NEAR(j["observer"]["kerrRadius"].get<double>(), 30.0, 1e-12);
    // Hovering and no velocity: at rest relative to the hovering observer.
    EXPECT_NEAR(j["observer"]["relativeToHovering"]["speed"].get<double>(), 0.0, 1e-7);
    EXPECT_NEAR(j["observer"]["relativeToHovering"]["gamma"].get<double>(), 1.0, 1e-12);
    // Schwarzschild: the Kerr-Schild slice normal has u_t = -1 / sqrt(1 + 2M/r), so relative to
    // the static observer gamma = 1 / sqrt(1 - (2M/r)^2) and v = 2M/r.
    EXPECT_NEAR(j["observer"]["relativeToSliceNormal"]["speed"].get<double>(), 2.0 / 30.0, 1e-9);
    EXPECT_NEAR(j["forces"]["hoverGravity"]["magnitude"].get<double>(), SchwarzschildHover(1.0, 30.0),
                kRel * SchwarzschildHover(1.0, 30.0));
    EXPECT_EQ(j["forces"]["properAccel_g"].get<double>(), 2.5);
    EXPECT_EQ(j["forces"]["tidal_g"].get<double>(), 0.1);
    EXPECT_EQ(j["time"]["timeline"].get<double>(), 12.5);
    EXPECT_FALSE(j.contains("ship"));
}
