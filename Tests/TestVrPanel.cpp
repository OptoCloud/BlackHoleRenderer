// Panel ray math (VR/PanelMath.h): flat and cylinder hits, the uv <-> pixel and uv <-> point maps.

#include "VR/PanelMath.h"

#include <gtest/gtest.h>

#include <cmath>

using namespace bhr;
using namespace bhr::vrpanel;

namespace {

constexpr double kTol = 1e-12;

Shape Flat(double w = 1.6, double aspect = 0.5) { return Shape{w, aspect, 0.0}; }

Ray Aim(DVec3 from, DVec3 to) { return Ray{from, glm::normalize(to - from)}; }

} // namespace

TEST(VrPanel, FlatCentreHit)
{
    const auto h = Intersect(Ray{DVec3(0, 0, 1.7), DVec3(0, 0, -1)}, Flat(), false);
    ASSERT_TRUE(h);
    EXPECT_NEAR(h->uv.x, 0.5, kTol);
    EXPECT_NEAR(h->uv.y, 0.5, kTol);
    EXPECT_NEAR(h->distance, 1.7, kTol);
}

TEST(VrPanel, FlatCornersAndEdgeMidpoints)
{
    const Shape s = Flat(1.6, 0.5);   // 1.6 x 0.8 m
    struct Case { double x, y, u, v; };
    const Case cases[] = {{-0.8, 0.4, 0, 0}, {0.8, 0.4, 1, 0}, {-0.8, -0.4, 0, 1}, {0.8, -0.4, 1, 1},
                          {0, 0.4, 0.5, 0}, {0, -0.4, 0.5, 1}, {-0.8, 0, 0, 0.5}, {0.8, 0, 1, 0.5}};
    for (const Case& c : cases)
    {
        const auto h = Intersect(Aim(DVec3(0.3, -0.2, 1.7), DVec3(c.x, c.y, 0)), s, false);
        ASSERT_TRUE(h) << c.x << " " << c.y;
        EXPECT_NEAR(h->uv.x, c.u, 1e-9);
        EXPECT_NEAR(h->uv.y, c.v, 1e-9);
    }
}

TEST(VrPanel, FlatJustInsideAndOutsideAnEdge)
{
    const Shape s = Flat();
    EXPECT_TRUE(Intersect(Aim(DVec3(0, 0, 1), DVec3(0.799, 0, 0)), s, false));
    EXPECT_FALSE(Intersect(Aim(DVec3(0, 0, 1), DVec3(0.801, 0, 0)), s, false));
    EXPECT_TRUE(Intersect(Aim(DVec3(0, 0, 1), DVec3(0, -0.399, 0)), s, false));
    EXPECT_FALSE(Intersect(Aim(DVec3(0, 0, 1), DVec3(0, -0.401, 0)), s, false));
}

TEST(VrPanel, FlatNoHitParallelAwayBehindBackFace)
{
    const Shape s = Flat();
    EXPECT_FALSE(Intersect(Ray{DVec3(0, 0, 1), DVec3(1, 0, 0)}, s, false));           // parallel
    EXPECT_FALSE(Intersect(Ray{DVec3(0, 0, 1), DVec3(0, 0, 1)}, s, false));           // pointing away
    EXPECT_FALSE(Intersect(Ray{DVec3(0, 0, -1), DVec3(0, 0, -1)}, s, false));         // origin behind, going further
    EXPECT_FALSE(Intersect(Ray{DVec3(0, 0, -1), DVec3(0, 0, 1)}, s, false));          // back face
    EXPECT_FALSE(Intersect(Ray{DVec3(0, 0, 1), DVec3(0, 0, 1)}, s, true));
    EXPECT_FALSE(Intersect(Ray{DVec3(0, 0, 1), DVec3(1, 0, 0)}, s, true));            // clamp does not rescue a parallel ray
}

TEST(VrPanel, ClampGivesTheNearestEdgePoint)
{
    const Shape s = Flat();
    const auto h = Intersect(Aim(DVec3(0, 0, 1), DVec3(2.0, -3.0, 0)), s, true);
    ASSERT_TRUE(h);
    EXPECT_DOUBLE_EQ(h->uv.x, 1.0);
    EXPECT_DOUBLE_EQ(h->uv.y, 1.0);
    const auto inside = Intersect(Aim(DVec3(0, 0, 1), DVec3(0.4, 0.1, 0)), s, true);
    const auto exact = Intersect(Aim(DVec3(0, 0, 1), DVec3(0.4, 0.1, 0)), s, false);
    ASSERT_TRUE(inside && exact);
    EXPECT_NEAR(inside->uv.x, exact->uv.x, kTol);
}

TEST(VrPanel, PoseInvariance)
{
    // The same panel-space ray under a set of rigid poses gives the same uv.
    const Shape s = Flat(1.2, 0.75);
    const Ray local = Aim(DVec3(0.2, 0.1, 1.5), DVec3(-0.31, 0.12, 0));
    const auto ref = Intersect(local, s, false);
    ASSERT_TRUE(ref);
    uint32_t seed = 12345;
    auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return static_cast<double>(seed >> 8) / 16777216.0; };
    for (int i = 0; i < 20; ++i)
    {
        DMat4 m = glm::rotate(DMat4(1.0), rnd() * 6.28, glm::normalize(DVec3(rnd() - 0.5, rnd() - 0.5, rnd() + 0.1)));
        m[3] = DVec4(rnd() * 10 - 5, rnd() * 10 - 5, rnd() * 10 - 5, 1.0);
        const Ray tracking{DVec3(m * DVec4(local.origin, 1.0)), DVec3(m * DVec4(local.dir, 0.0))};
        const auto h = Intersect(ToPanelSpace(tracking, m), s, false);
        ASSERT_TRUE(h);
        EXPECT_NEAR(h->uv.x, ref->uv.x, 1e-11);
        EXPECT_NEAR(h->uv.y, ref->uv.y, 1e-11);
        EXPECT_NEAR(h->distance, ref->distance, 1e-11);
    }
}

TEST(VrPanel, UvToPanelPointRoundTrip)
{
    for (const double curvature : {0.0, 0.1, 0.4})
    {
        const Shape s{1.6, 0.5, curvature};
        const Ray ray = Aim(DVec3(0.1, 0.05, 1.8), UvToPanelPoint(DVec2(0.7, 0.3), s));
        const auto h = Intersect(ray, s, false);
        ASSERT_TRUE(h) << curvature;
        EXPECT_NEAR(h->uv.x, 0.7, 1e-9) << curvature;
        EXPECT_NEAR(h->uv.y, 0.3, 1e-9) << curvature;
        const DVec3 onRay = ray.origin + ray.dir * h->distance;
        EXPECT_LT(glm::length(onRay - UvToPanelPoint(h->uv, s)), 1e-9) << curvature;
    }
}

TEST(VrPanel, UvToPixel)
{
    const DVec2 a = UvToPixel(DVec2(0.0, 0.0), 1600, 800);
    EXPECT_DOUBLE_EQ(a.x, 0.0);
    EXPECT_DOUBLE_EQ(a.y, 0.0);
    const DVec2 b = UvToPixel(DVec2(1.0, 1.0), 1600, 800);
    EXPECT_LT(b.x, 1600.0);
    EXPECT_LT(b.y, 800.0);
    EXPECT_GT(b.x, 1599.999);
    const DVec2 c = UvToPixel(DVec2(0.25, 0.5), 400, 200);          // another display size
    EXPECT_DOUBLE_EQ(c.x, 100.0);
    EXPECT_DOUBLE_EQ(c.y, 100.0);
    const DVec2 d = UvToPixel(DVec2(-1.0, 7.0), 10, 10);            // out of range clamps
    EXPECT_DOUBLE_EQ(d.x, 0.0);
    EXPECT_LT(d.y, 10.0);
}

TEST(VrPanel, AspectComesFromTheShapeNotThePixelSize)
{
    const Shape s = Flat(2.0, 0.25);       // 2.0 x 0.5 m
    const auto h = Intersect(Aim(DVec3(0, 0, 1), DVec3(0.5, 0.25, 0)), s, false);
    ASSERT_TRUE(h);
    EXPECT_NEAR(h->uv.x, 0.75, kTol);
    EXPECT_NEAR(h->uv.y, 0.0, kTol);
}

TEST(VrPanel, CylinderFromTheAxisMatchesTheClosedForm)
{
    const Shape s{1.6, 0.5, 0.25};
    const double r = Radius(s);
    for (const double theta : {-0.3, -0.1, 0.0, 0.2, 0.35})
    {
        const Ray ray{DVec3(0, 0, r), DVec3(std::sin(theta), 0, -std::cos(theta))};
        const auto h = Intersect(ray, s, false);
        ASSERT_TRUE(h) << theta;
        EXPECT_NEAR(h->uv.x, 0.5 + theta * r / s.widthM, 1e-12) << theta;
        EXPECT_NEAR(h->distance, r, 1e-12);
    }
}

TEST(VrPanel, CylinderMissesThePatchButHitsTheCylinder)
{
    const Shape s{1.6, 0.5, 0.25};
    const double r = Radius(s);
    const double half = 0.5 * s.widthM / r;
    const double theta = half + 0.2;
    const Ray ray{DVec3(0, 0, r), DVec3(std::sin(theta), 0, -std::cos(theta))};
    EXPECT_FALSE(Intersect(ray, s, false));
    const auto clamped = Intersect(ray, s, true);
    ASSERT_TRUE(clamped);
    EXPECT_NEAR(clamped->uv.x, 1.0, 1e-12);
}

TEST(VrPanel, CylinderBackFaceAndOutsideViewer)
{
    const Shape s{1.6, 0.5, 0.25};
    EXPECT_FALSE(Intersect(Ray{DVec3(0, 0, -2), DVec3(0, 0, 1)}, s, false));   // from behind the panel
    EXPECT_FALSE(Intersect(Ray{DVec3(0, 0, 0.5), DVec3(0, 0, 1)}, s, false));  // away from it
}

TEST(VrPanel, CylinderConvergesToFlatAsCurvatureFalls)
{
    const Ray ray = Aim(DVec3(0.1, 0.0, 2.0), DVec3(0.5, 0.1, 0.0));
    const auto flat = Intersect(ray, Flat(1.6, 0.5), false);
    ASSERT_TRUE(flat);
    auto err = [&](double c) {
        const auto h = Intersect(ray, Shape{1.6, 0.5, c}, false);
        EXPECT_TRUE(h);
        return h ? std::abs(h->uv.x - flat->uv.x) : 1.0;
    };
    const double e1 = err(0.025), e2 = err(0.0125), e3 = err(0.00625);
    EXPECT_LT(e2, 0.6 * e1);
    EXPECT_LT(e3, 0.6 * e2);
}

TEST(VrPanel, PanelFrameFacesTheViewer)
{
    const Shape s{1.6, 0.5, 0.25};
    const double r = Radius(s);
    const DMat4 f = UvToPanelFrame(DVec2(0.9, 0.5), s);
    const DVec3 normal = DVec3(f[2]);
    const DVec3 toAxis = DVec3(0, 0, r) - DVec3(f[3]);
    EXPECT_NEAR(glm::dot(normal, glm::normalize(toAxis)), 1.0, 1e-12);
    EXPECT_NEAR(glm::length(toAxis), r, 1e-12);
    const DMat4 flat = UvToPanelFrame(DVec2(0.9, 0.5), Flat());
    EXPECT_NEAR(flat[2][2], 1.0, kTol);
}
