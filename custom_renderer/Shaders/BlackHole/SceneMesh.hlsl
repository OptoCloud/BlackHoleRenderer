// BlackHole/SceneMesh.hlsl - segment vs triangle-mesh BVH, for the scene object's
// "mesh" shape. A line-for-line port of bhr::mesh::IntersectSegment (Assets/MeshBvh.cpp),
// which is unit-tested against brute force; keep the two in step.
//
// Only compiled where BHR_SCENE_MESH is defined BEFORE the includes (the final
// transport pass). The preview pass does not bind the mesh buffers and shows the
// object's bounding sphere instead.

#ifndef BLACKHOLE_SCENE_MESH_HLSL
#define BLACKHOLE_SCENE_MESH_HLSL

#ifdef BHR_SCENE_MESH

struct BvhNode
{
    float3 bmin;
    uint   leftFirst;   // inner: left child (right = left + 1); leaf: first triangle
    float3 bmax;
    uint   count;       // 0 = inner, > 0 = leaf
};

struct MeshTri
{
    float3 v0; float pad0;
    float3 e1; float pad1;
    float3 e2; float pad2;
};

[[vk::binding(0, 3)]] StructuredBuffer<BvhNode> g_MeshNodes;
[[vk::binding(1, 3)]] StructuredBuffer<MeshTri> g_MeshTris;

struct MeshHit
{
    float  t;        // segment parameter in [0,1]; 2 = miss
    float3 normal;   // geometric normal, mesh-local
};

// p0 -> p1 in MESH-LOCAL space (the mesh is normalized to half-extent 1).
MeshHit MeshTraceSegment(float3 p0, float3 p1)
{
    MeshHit h;
    h.t = 2.0;
    h.normal = float3(0, 0, 1);

    float3 d = p1 - p0;
    float3 sd = float3(abs(d.x) > 1e-20 ? d.x : (d.x < 0.0 ? -1e-20 : 1e-20),
                       abs(d.y) > 1e-20 ? d.y : (d.y < 0.0 ? -1e-20 : 1e-20),
                       abs(d.z) > 1e-20 ? d.z : (d.z < 0.0 ? -1e-20 : 1e-20));
    float3 invD = 1.0 / sd;
    float  best = 1.0;

    uint stack[48];
    int  sp = 0;
    stack[sp++] = 0u;
    [loop] while (sp > 0)
    {
        BvhNode n = g_MeshNodes[stack[--sp]];

        // Slab test against [0, best].
        float3 ta = (n.bmin - p0) * invD;
        float3 tb = (n.bmax - p0) * invD;
        float3 tlo = min(ta, tb), thi = max(ta, tb);
        float  t0 = max(max(tlo.x, tlo.y), max(tlo.z, 0.0));
        float  t1 = min(min(thi.x, thi.y), min(thi.z, best));
        if (t0 > t1) continue;

        if (n.count > 0u)
        {
            [loop] for (uint i = n.leftFirst; i < n.leftFirst + n.count; ++i)
            {
                MeshTri tr = g_MeshTris[i];
                float3 pv  = cross(d, tr.e2);
                float  det = dot(tr.e1, pv);
                if (abs(det) < 1e-12) continue;
                float  inv = 1.0 / det;
                float3 tv  = p0 - tr.v0;
                float  u   = dot(tv, pv) * inv;
                if (u < 0.0 || u > 1.0) continue;
                float3 qv  = cross(tv, tr.e1);
                float  v   = dot(d, qv) * inv;
                if (v < 0.0 || u + v > 1.0) continue;
                float  t   = dot(tr.e2, qv) * inv;
                if (t < 0.0 || t > best) continue;
                best = t;
                h.t = t;
                h.normal = normalize(cross(tr.e1, tr.e2));
            }
        }
        else if (sp + 2 <= 48)
        {
            stack[sp++] = n.leftFirst;
            stack[sp++] = n.leftFirst + 1u;
        }
    }
    return h;
}

#endif // BHR_SCENE_MESH
#endif // BLACKHOLE_SCENE_MESH_HLSL
