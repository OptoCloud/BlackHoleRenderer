// Mesh import + BVH (Assets/MeshBvh.h). The GPU traversal in SceneMesh.hlsl is a port
// of IntersectSegment, so proving the CPU version against brute force is what makes
// the shader trustworthy.

#include <gtest/gtest.h>

#include "Assets/MeshBvh.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <random>

namespace bhr {

using namespace bhr::mesh;

namespace {
// A lumpy UV sphere: enough triangles (and enough variation in size) to make a real tree.
std::vector<Vec3> MakeLumpySphere(int stacks, int slices)
{
    auto point = [&](int i, int j) {
        const float th = 3.14159265f * i / stacks, ph = 6.2831853f * j / slices;
        const float r  = 1.0f + 0.25f * std::sin(5.0f * th) * std::cos(3.0f * ph);
        return Vec3(r * std::sin(th) * std::cos(ph), r * std::sin(th) * std::sin(ph), 0.6f * r * std::cos(th));
    };
    std::vector<Vec3> v;
    for (int i = 0; i < stacks; ++i)
        for (int j = 0; j < slices; ++j)
        {
            const Vec3 a = point(i, j), b = point(i + 1, j), c = point(i + 1, j + 1), d = point(i, j + 1);
            v.insert(v.end(), {a, b, c, a, c, d});
        }
    return v;
}
} // namespace

TEST(MeshBvh, NormalizedToUnitHalfExtent)
{
    MeshBvh bvh = BuildBvh(MakeLumpySphere(24, 48));
    ASSERT_FALSE(bvh.nodes.empty());
    const GpuBvhNode& root = bvh.nodes[0];
    float maxHalf = 0.0f;
    for (int a = 0; a < 3; ++a)
    {
        EXPECT_NEAR(root.bmin[a] + root.bmax[a], 0.0f, 1e-4f) << "centred, axis " << a;
        maxHalf = std::fmax(maxHalf, root.bmax[a]);
    }
    EXPECT_NEAR(maxHalf, 1.0f, 1e-4f);
    EXPECT_LE(bvh.maxDepth, 60);
}

TEST(MeshBvh, TraversalMatchesBruteForce)
{
    MeshBvh bvh = BuildBvh(MakeLumpySphere(40, 80));          // ~6400 triangles
    ASSERT_GT(bvh.tris.size(), 5000u);

    std::mt19937 rng(7);
    std::uniform_real_distribution<float> u(-1.6f, 1.6f);
    int hits = 0;
    for (int k = 0; k < 4000; ++k)
    {
        const Vec3 p0(u(rng), u(rng), u(rng)), p1(u(rng), u(rng), u(rng));
        Vec3 n(0.0f);
        const float a = IntersectSegment(bvh, p0, p1, &n);
        const float b = IntersectSegmentBruteForce(bvh, p0, p1);
        ASSERT_NEAR(a, b, 1e-5f) << "segment " << k;
        if (a <= 1.0f) { ++hits; EXPECT_NEAR(glm::length(n), 1.0f, 1e-4f); }
    }
    EXPECT_GT(hits, 500) << "the test must actually exercise hits";
    EXPECT_LT(hits, 3900) << "...and misses";
}

TEST(MeshBvh, SegmentThatStopsShortMisses)
{
    // A chord is a SEGMENT, not a ray: geometry beyond its far end must not count.
    MeshBvh bvh = BuildBvh(MakeLumpySphere(16, 32));
    EXPECT_GT(IntersectSegment(bvh, Vec3(-5, 0, 0), Vec3(-3, 0, 0)), 1.0f);
    EXPECT_LE(IntersectSegment(bvh, Vec3(-5, 0, 0), Vec3(0, 0, 0)), 1.0f);
}

TEST(MeshBvh, ObjRoundTrip)
{
    const char* path = "bhr_test_cube.obj";
    {
        std::ofstream f(path);
        f << "v -1 -1 -1\nv 1 -1 -1\nv 1 1 -1\nv -1 1 -1\nv -1 -1 3\nv 1 -1 3\nv 1 1 3\nv -1 1 3\n"
             "f 1 2 3 4\nf 5/1/1 6/2/1 7/3/1 8/4/1\nf 1 2 6 5\nf 2 3 7 6\nf 3 4 8 7\nf -5 -8 -4 -1\n";
    }
    std::vector<Vec3> tris = LoadMeshTriangles(path);
    std::remove(path);
    EXPECT_EQ(tris.size(), 6u * 2u * 3u);                     // 6 quads, fan-triangulated

    MeshBvh bvh = BuildBvh(tris);
    // The box is 2 x 2 x 4: normalized so the LONG axis has half-extent 1.
    EXPECT_NEAR(bvh.nodes[0].bmax[2], 1.0f, 1e-5f);
    EXPECT_NEAR(bvh.nodes[0].bmax[0], 0.5f, 1e-5f);
    const float t = IntersectSegment(bvh, Vec3(0, 0, 3), Vec3(0, 0, -3));
    EXPECT_NEAR(t, (3.0f - 1.0f) / 6.0f, 1e-5f);              // enters the top face at z = +1
}

TEST(MeshBvh, UnsupportedAndMissingFilesThrow)
{
    EXPECT_THROW(LoadMeshTriangles("model.fbx"), std::runtime_error);
    EXPECT_THROW(LoadMeshTriangles("definitely_not_here.obj"), std::runtime_error);
}

TEST(MeshBvh, PlaceholderIsValidAndOutOfTheWay)
{
    MeshBvh p = MakePlaceholder();
    ASSERT_EQ(p.nodes.size(), 1u);
    ASSERT_EQ(p.tris.size(), 1u);
    EXPECT_GT(IntersectSegment(p, Vec3(-2, -2, -2), Vec3(2, 2, 2)), 1.0f);
}

} // namespace bhr
