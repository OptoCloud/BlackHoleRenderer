#pragma once

// Assets/MeshBvh.h - triangle meshes for the scene object: load (OBJ / glTF / GLB),
// normalize, build a bounding volume hierarchy, and flatten it into the two plain
// arrays the transport shader traverses (Shaders/BlackHole/SceneMesh.hlsl).
//
// Why a BVH and not a vertex/index buffer for the rasterizer: nothing here is
// rasterized. Rays are curved, so each integration step tests its straight chord
// against the object; for a mesh that test is "segment vs N triangles", and a BVH
// turns N into ~log N. The same CPU traversal below is the reference the GPU code is
// a port of, and what the unit tests check against brute force.

#include "Utils/Math.h"

#include <cstdint>
#include <string>
#include <vector>

namespace bhr::mesh {

// GPU layouts (std430-compatible: vec3 + scalar packs to 16 bytes).
struct GpuBvhNode
{
    float    bmin[3];
    uint32_t leftFirst;   // inner: index of the left child (right = left + 1); leaf: first triangle
    float    bmax[3];
    uint32_t count;       // 0 = inner node, > 0 = leaf with `count` triangles
};
static_assert(sizeof(GpuBvhNode) == 32, "GpuBvhNode must be 32 bytes");

struct GpuTri
{
    float v0[3]; float pad0;
    float e1[3]; float pad1;   // v1 - v0
    float e2[3]; float pad2;   // v2 - v0
};
static_assert(sizeof(GpuTri) == 48, "GpuTri must be 48 bytes");

struct MeshBvh
{
    std::vector<GpuBvhNode> nodes;   // nodes[0] is the root
    std::vector<GpuTri>     tris;    // reordered so every leaf is a contiguous run
    size_t                  sourceTriangles = 0;
    int                     maxDepth = 0;
};

// Load every triangle of a model as a flat list of positions (3 per triangle), with
// node transforms applied. Supports .obj, .gltf and .glb. Throws std::runtime_error
// with a readable message on failure.
std::vector<Vec3> LoadMeshTriangles(const std::string& path);

// Build the hierarchy. The mesh is first NORMALIZED: centred on its bounding box and
// uniformly scaled so its largest half-extent is 1. The renderer then places it with
// the scene object's position / size / spin / tilt, exactly like the analytic shapes.
// Degenerate (zero-area) triangles are dropped.
MeshBvh BuildBvh(const std::vector<Vec3>& triangleVerts);

// A valid one-triangle mesh far outside the unit cube: what the GPU buffers hold when
// no model is loaded (the descriptor must always point at something).
MeshBvh MakePlaceholder();

// First intersection of the segment p0 -> p1 (mesh-local space) with the mesh.
// Returns the segment parameter t in [0,1], or 2.0 for a miss; writes the geometric
// normal when normalOut != nullptr. The GPU traversal is a line-for-line port.
float IntersectSegment(const MeshBvh& bvh, const Vec3& p0, const Vec3& p1, Vec3* normalOut = nullptr);

// Same result by testing every triangle. Tests only.
float IntersectSegmentBruteForce(const MeshBvh& bvh, const Vec3& p0, const Vec3& p1);

} // namespace bhr::mesh
