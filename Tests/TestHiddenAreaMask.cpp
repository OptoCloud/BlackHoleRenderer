// VR hidden-area mask (Source/VR/HiddenAreaMask.h): the triangle rasteriser against exact
// pixel counts and against the triangles' area, and the simulated headset's stand-in mesh.

#include "VR/HiddenAreaMask.h"

#include <gtest/gtest.h>

#include <cmath>
#include <numeric>

using namespace bhr;

namespace {

size_t Count(const std::vector<uint8_t>& m)
{
    return static_cast<size_t>(std::count(m.begin(), m.end(), uint8_t{1}));
}

double TriArea(Vec2 a, Vec2 b, Vec2 c)
{
    return 0.5 * std::abs((static_cast<double>(b.x) - a.x) * (static_cast<double>(c.y) - a.y)
                        - (static_cast<double>(b.y) - a.y) * (static_cast<double>(c.x) - a.x));
}

} // namespace

// Half the image below the anti-diagonal: pixel centres with (x + 0.5) + (y + 0.5) <= 8,
// edges inclusive, so x + y <= 7: 8 + 7 + ... + 1 = 36 pixels. Either winding.
TEST(HiddenAreaMask, RightTriangleCountsPixelCentres)
{
    const std::vector<Vec2> ccw = {Vec2(0, 0), Vec2(1, 0), Vec2(0, 1)};
    const std::vector<Vec2> cw  = {Vec2(0, 0), Vec2(0, 1), Vec2(1, 0)};
    const auto a = hmd::RasterizeHiddenArea(ccw, 8, 8);
    const auto b = hmd::RasterizeHiddenArea(cw, 8, 8);
    EXPECT_EQ(Count(a), 36u);
    EXPECT_EQ(a, b);
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x)
            EXPECT_EQ(a[y * 8 + x], (x + y <= 7) ? 1 : 0) << x << "," << y;
    // v down: the triangle sits at the top. Flipped it sits at the bottom.
    const auto f = hmd::RasterizeHiddenArea(ccw, 8, 8, /*flipV=*/true);
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x)
            EXPECT_EQ(f[y * 8 + x], a[(7 - y) * 8 + x]) << x << "," << y;
}

// The simulated mesh: its band triangles tile the region between the ellipse and the image
// border without overlap, so the pixels they cover match their summed area to within the
// pixels their edges cross. The bound per edge is the unit squares a segment can touch:
// |dx| + |dy| + 2 in pixels. The optical centre stays visible, the outer corners hidden.
TEST(HiddenAreaMask, SimulatedMeshCoverageMatchesArea)
{
    constexpr uint32_t W = 1008, H = 1120;
    for (int eye = 0; eye < 2; ++eye)
    {
        std::vector<Vec2> mesh = hmd::MakeSimHiddenAreaMesh(eye);
        ASSERT_GE(mesh.size(), 9u);
        ASSERT_EQ(mesh.size() % 3, 0u);
        mesh.resize(mesh.size() - 3);   // the nose triangle overlaps the band

        double area = 0.0, bound = 0.0;
        for (size_t t = 0; t < mesh.size(); t += 3)
        {
            area += TriArea(mesh[t], mesh[t + 1], mesh[t + 2]);
            for (int e = 0; e < 3; ++e)
            {
                const Vec2 a = mesh[t + e], b = mesh[t + (e + 1) % 3];
                bound += std::abs(b.x - a.x) * W + std::abs(b.y - a.y) * H + 2.0;
            }
        }
        const auto mask = hmd::RasterizeHiddenArea(mesh, W, H);
        const double covered = static_cast<double>(Count(mask));
        const double expected = area * W * H;
        EXPECT_NEAR(covered, expected, bound) << "eye " << eye;
        // A real check, not a vacuous one: the bound is a small part of the area.
        EXPECT_LT(bound, 0.5 * expected);
        // The hidden band is a sizeable but minor part of the view.
        EXPECT_GT(covered / (W * H), 0.05);
        EXPECT_LT(covered / (W * H), 0.40);

        EXPECT_EQ(mask[(H / 2) * W + W / 2], 0) << "centre hidden, eye " << eye;
        EXPECT_EQ(mask[0], 1);
        EXPECT_EQ(mask[W - 1], 1);
        EXPECT_EQ(mask[(H - 1) * W], 1);
        EXPECT_EQ(mask[(H - 1) * W + W - 1], 1);
    }
}

// The two eyes are mirror images (u -> 1 - u).
TEST(HiddenAreaMask, SimulatedEyesAreMirrored)
{
    constexpr uint32_t W = 256, H = 288;
    const auto l = hmd::RasterizeHiddenArea(hmd::MakeSimHiddenAreaMesh(0), W, H);
    const auto r = hmd::RasterizeHiddenArea(hmd::MakeSimHiddenAreaMesh(1), W, H);
    size_t differ = 0;
    for (uint32_t y = 0; y < H; ++y)
        for (uint32_t x = 0; x < W; ++x)
            differ += l[y * W + x] != r[y * W + (W - 1 - x)];
    // Mirrored vertices are not bit-identical in float, so pixel centres exactly on an
    // edge may land either way; allow a sliver well under one row.
    EXPECT_LT(differ, W / 4);
}
