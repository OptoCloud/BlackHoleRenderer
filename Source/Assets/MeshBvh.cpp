#include "Assets/MeshBvh.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>

// tinygltf: geometry only. Images are never decoded (no textures here), which also
// keeps this translation unit from defining a second copy of the stb_image symbols
// that Assets/ImageLoader.cpp already owns.
#define TINYGLTF_IMPLEMENTATION
#define TINYGLTF_NO_STB_IMAGE
#define TINYGLTF_NO_STB_IMAGE_WRITE
#define TINYGLTF_NO_EXTERNAL_IMAGE
#include <tiny_gltf.h>

namespace bhr::mesh {

namespace {

std::string LowerExt(const std::string& path)
{
    const size_t dot = path.find_last_of('.');
    std::string e = (dot == std::string::npos) ? "" : path.substr(dot);
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return e;
}

// ---- Wavefront OBJ: positions + faces only (fan-triangulated, negative indices ok) ----
std::vector<Vec3> LoadObj(const std::string& path)
{
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot open '" + path + "'");

    std::vector<Vec3> pos, out;
    std::string line;
    while (std::getline(in, line))
    {
        if (line.size() < 2) continue;
        if (line[0] == 'v' && (line[1] == ' ' || line[1] == '\t'))
        {
            std::istringstream ss(line.substr(2));
            Vec3 p(0.0f);
            ss >> p.x >> p.y >> p.z;
            pos.push_back(p);
        }
        else if (line[0] == 'f' && (line[1] == ' ' || line[1] == '\t'))
        {
            std::istringstream ss(line.substr(2));
            std::vector<int> idx;
            std::string tok;
            while (ss >> tok)
            {
                const int raw = std::atoi(tok.c_str());          // "12/3/4" -> 12
                if (raw == 0) continue;
                const int i = raw > 0 ? raw - 1 : static_cast<int>(pos.size()) + raw;
                if (i >= 0 && i < static_cast<int>(pos.size())) idx.push_back(i);
            }
            for (size_t k = 2; k < idx.size(); ++k)
            {
                out.push_back(pos[idx[0]]);
                out.push_back(pos[idx[k - 1]]);
                out.push_back(pos[idx[k]]);
            }
        }
    }
    return out;
}

// ---- glTF / GLB ----
glm::mat4 NodeLocalMatrix(const tinygltf::Node& n)
{
    if (n.matrix.size() == 16)
    {
        glm::mat4 m(1.0f);
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r)
                m[c][r] = static_cast<float>(n.matrix[static_cast<size_t>(c) * 4 + r]);   // column-major
        return m;
    }
    glm::mat4 T(1.0f), R(1.0f), S(1.0f);
    if (n.translation.size() == 3)
        T[3] = glm::vec4(static_cast<float>(n.translation[0]), static_cast<float>(n.translation[1]),
                         static_cast<float>(n.translation[2]), 1.0f);
    if (n.rotation.size() == 4)
    {
        const float x = static_cast<float>(n.rotation[0]), y = static_cast<float>(n.rotation[1]);
        const float z = static_cast<float>(n.rotation[2]), w = static_cast<float>(n.rotation[3]);
        R[0] = glm::vec4(1 - 2 * (y * y + z * z), 2 * (x * y + z * w),     2 * (x * z - y * w),     0);
        R[1] = glm::vec4(2 * (x * y - z * w),     1 - 2 * (x * x + z * z), 2 * (y * z + x * w),     0);
        R[2] = glm::vec4(2 * (x * z + y * w),     2 * (y * z - x * w),     1 - 2 * (x * x + y * y), 0);
    }
    if (n.scale.size() == 3)
    {
        S[0][0] = static_cast<float>(n.scale[0]);
        S[1][1] = static_cast<float>(n.scale[1]);
        S[2][2] = static_cast<float>(n.scale[2]);
    }
    return T * R * S;
}

void AppendPrimitive(const tinygltf::Model& model, const tinygltf::Primitive& prim,
                     const glm::mat4& world, std::vector<Vec3>& out)
{
    if (prim.mode != TINYGLTF_MODE_TRIANGLES && prim.mode != -1) return;
    const auto it = prim.attributes.find("POSITION");
    if (it == prim.attributes.end()) return;

    const tinygltf::Accessor&   pa = model.accessors[static_cast<size_t>(it->second)];
    if (pa.type != TINYGLTF_TYPE_VEC3 || pa.componentType != TINYGLTF_COMPONENT_TYPE_FLOAT) return;
    const tinygltf::BufferView& pv = model.bufferViews[static_cast<size_t>(pa.bufferView)];
    const tinygltf::Buffer&     pb = model.buffers[static_cast<size_t>(pv.buffer)];
    const size_t pStride = pv.byteStride ? pv.byteStride : sizeof(float) * 3;
    const unsigned char* pBase = pb.data.data() + pv.byteOffset + pa.byteOffset;

    auto position = [&](size_t i) {
        float f[3];
        std::memcpy(f, pBase + i * pStride, sizeof(f));
        const glm::vec4 w = world * glm::vec4(f[0], f[1], f[2], 1.0f);
        return Vec3(w.x, w.y, w.z);
    };

    if (prim.indices < 0)
    {
        for (size_t i = 0; i + 2 < pa.count; i += 3)
        { out.push_back(position(i)); out.push_back(position(i + 1)); out.push_back(position(i + 2)); }
        return;
    }

    const tinygltf::Accessor&   ia = model.accessors[static_cast<size_t>(prim.indices)];
    const tinygltf::BufferView& iv = model.bufferViews[static_cast<size_t>(ia.bufferView)];
    const tinygltf::Buffer&     ib = model.buffers[static_cast<size_t>(iv.buffer)];
    const unsigned char* iBase = ib.data.data() + iv.byteOffset + ia.byteOffset;
    size_t iSize = 0;
    switch (ia.componentType)
    {
        case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:  iSize = 1; break;
        case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT: iSize = 2; break;
        case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT:   iSize = 4; break;
        default: return;
    }
    const size_t iStride = iv.byteStride ? iv.byteStride : iSize;
    auto index = [&](size_t k) -> size_t {
        const unsigned char* p = iBase + k * iStride;
        if (iSize == 1) return *p;
        if (iSize == 2) { uint16_t v; std::memcpy(&v, p, 2); return v; }
        uint32_t v; std::memcpy(&v, p, 4); return v;
    };
    for (size_t k = 0; k + 2 < ia.count; k += 3)
    {
        const size_t a = index(k), b = index(k + 1), c = index(k + 2);
        if (a >= pa.count || b >= pa.count || c >= pa.count) continue;
        out.push_back(position(a)); out.push_back(position(b)); out.push_back(position(c));
    }
}

void WalkNode(const tinygltf::Model& model, int nodeIndex, const glm::mat4& parent, std::vector<Vec3>& out, int depth)
{
    if (nodeIndex < 0 || nodeIndex >= static_cast<int>(model.nodes.size()) || depth > 64) return;
    const tinygltf::Node& n = model.nodes[static_cast<size_t>(nodeIndex)];
    const glm::mat4 world = parent * NodeLocalMatrix(n);
    if (n.mesh >= 0 && n.mesh < static_cast<int>(model.meshes.size()))
        for (const tinygltf::Primitive& prim : model.meshes[static_cast<size_t>(n.mesh)].primitives)
            AppendPrimitive(model, prim, world, out);
    for (int child : n.children) WalkNode(model, child, world, out, depth + 1);
}

std::vector<Vec3> LoadGltf(const std::string& path, bool binary)
{
    tinygltf::Model    model;
    tinygltf::TinyGLTF loader;
    // Geometry only: accept every image without decoding it.
    loader.SetImageLoader([](tinygltf::Image*, const int, std::string*, std::string*, int, int,
                             const unsigned char*, int, void*) { return true; }, nullptr);
    std::string err, warn;
    const bool ok = binary ? loader.LoadBinaryFromFile(&model, &err, &warn, path)
                           : loader.LoadASCIIFromFile(&model, &err, &warn, path);
    if (!ok) throw std::runtime_error("glTF load failed: " + (err.empty() ? std::string("unknown error") : err));

    std::vector<Vec3> out;
    if (!model.scenes.empty())
    {
        const int si = model.defaultScene >= 0 ? model.defaultScene : 0;
        for (int root : model.scenes[static_cast<size_t>(si)].nodes)
            WalkNode(model, root, glm::mat4(1.0f), out, 0);
    }
    if (out.empty())                                   // no scene graph: take every mesh as-is
        for (const tinygltf::Mesh& m : model.meshes)
            for (const tinygltf::Primitive& prim : m.primitives)
                AppendPrimitive(model, prim, glm::mat4(1.0f), out);
    return out;
}

// ---- BVH build ----
struct BuildTri { Vec3 v0, v1, v2, centroid, bmin, bmax; };

struct Aabb
{
    Vec3 lo = Vec3(std::numeric_limits<float>::max());
    Vec3 hi = Vec3(-std::numeric_limits<float>::max());
    void Grow(const Vec3& p) { lo = glm::min(lo, p); hi = glm::max(hi, p); }
};

// Möller-Trumbore against a SEGMENT: origin o, direction d = p1 - p0 (not normalized),
// so the returned t is already the segment parameter.
inline bool HitTri(const GpuTri& tr, const Vec3& o, const Vec3& d, float tMax, float& tOut)
{
    const Vec3 v0(tr.v0[0], tr.v0[1], tr.v0[2]), e1(tr.e1[0], tr.e1[1], tr.e1[2]), e2(tr.e2[0], tr.e2[1], tr.e2[2]);
    const Vec3 pv = glm::cross(d, e2);
    const float det = glm::dot(e1, pv);
    if (std::fabs(det) < 1e-12f) return false;
    const float inv = 1.0f / det;
    const Vec3 tv = o - v0;
    const float u = glm::dot(tv, pv) * inv;
    if (u < 0.0f || u > 1.0f) return false;
    const Vec3 qv = glm::cross(tv, e1);
    const float v = glm::dot(d, qv) * inv;
    if (v < 0.0f || u + v > 1.0f) return false;
    const float t = glm::dot(e2, qv) * inv;
    if (t < 0.0f || t > tMax) return false;
    tOut = t;
    return true;
}

// Slab test of a segment against a box; true if they overlap within [0, tMax].
inline bool HitBox(const GpuBvhNode& n, const Vec3& o, const Vec3& invD, float tMax)
{
    float t0 = 0.0f, t1 = tMax;
    for (int a = 0; a < 3; ++a)
    {
        float ta = (n.bmin[a] - o[a]) * invD[a];
        float tb = (n.bmax[a] - o[a]) * invD[a];
        if (ta > tb) std::swap(ta, tb);
        t0 = std::max(t0, ta);
        t1 = std::min(t1, tb);
        if (t0 > t1) return false;
    }
    return true;
}

inline Vec3 SafeInverse(const Vec3& d)
{
    auto inv = [](float v) { return 1.0f / (std::fabs(v) > 1e-20f ? v : (v < 0.0f ? -1e-20f : 1e-20f)); };
    return Vec3(inv(d.x), inv(d.y), inv(d.z));
}

} // namespace

std::vector<Vec3> LoadMeshTriangles(const std::string& path)
{
    const std::string ext = LowerExt(path);
    std::vector<Vec3> tris;
    if      (ext == ".obj")  tris = LoadObj(path);
    else if (ext == ".gltf") tris = LoadGltf(path, false);
    else if (ext == ".glb")  tris = LoadGltf(path, true);
    else throw std::runtime_error("unsupported mesh format '" + ext + "' (use .obj, .gltf or .glb)");

    if (tris.size() < 3) throw std::runtime_error("no triangles found in '" + path + "'");
    return tris;
}

MeshBvh BuildBvh(const std::vector<Vec3>& verts)
{
    // Normalize: centre on the bounding box, largest half-extent = 1.
    Aabb all;
    for (const Vec3& p : verts) all.Grow(p);
    const Vec3  centre = (all.lo + all.hi) * 0.5f;
    const Vec3  ext    = (all.hi - all.lo) * 0.5f;
    const float scale  = 1.0f / std::max(std::max(ext.x, ext.y), std::max(ext.z, 1e-20f));

    std::vector<BuildTri> tris;
    tris.reserve(verts.size() / 3);
    for (size_t i = 0; i + 2 < verts.size(); i += 3)
    {
        BuildTri t;
        t.v0 = (verts[i] - centre) * scale; t.v1 = (verts[i + 1] - centre) * scale; t.v2 = (verts[i + 2] - centre) * scale;
        if (glm::length(glm::cross(t.v1 - t.v0, t.v2 - t.v0)) < 1e-14f) continue;      // zero area
        t.bmin = glm::min(t.v0, glm::min(t.v1, t.v2));
        t.bmax = glm::max(t.v0, glm::max(t.v1, t.v2));
        t.centroid = (t.v0 + t.v1 + t.v2) / 3.0f;
        tris.push_back(t);
    }

    MeshBvh out;
    out.sourceTriangles = verts.size() / 3;
    if (tris.empty()) return MakePlaceholder();

    // Median split on the longest axis of the centroid bounds; leaves hold <= 4
    // triangles. Children are allocated as adjacent pairs so an inner node stores one
    // index. Iterative (explicit work list): a million-triangle model must not recurse.
    struct Work { uint32_t node, first, count; int depth; };
    out.nodes.reserve(tris.size() * 2);
    out.nodes.push_back(GpuBvhNode{});
    std::vector<Work> work{{0u, 0u, static_cast<uint32_t>(tris.size()), 0}};

    while (!work.empty())
    {
        const Work w = work.back();
        work.pop_back();
        out.maxDepth = std::max(out.maxDepth, w.depth);

        Aabb box, cbox;
        for (uint32_t i = w.first; i < w.first + w.count; ++i)
        { box.Grow(tris[i].bmin); box.Grow(tris[i].bmax); cbox.Grow(tris[i].centroid); }

        GpuBvhNode& n = out.nodes[w.node];
        for (int a = 0; a < 3; ++a) { n.bmin[a] = box.lo[a]; n.bmax[a] = box.hi[a]; }

        const Vec3 cext = cbox.hi - cbox.lo;
        const int  axis = (cext.x >= cext.y && cext.x >= cext.z) ? 0 : (cext.y >= cext.z ? 1 : 2);
        if (w.count <= 4 || cext[axis] < 1e-12f || w.depth >= 60)
        {
            n.leftFirst = w.first;
            n.count     = w.count;
            continue;
        }

        const uint32_t mid = w.first + w.count / 2;
        std::nth_element(tris.begin() + w.first, tris.begin() + mid, tris.begin() + w.first + w.count,
                         [axis](const BuildTri& a, const BuildTri& b) { return a.centroid[axis] < b.centroid[axis]; });

        const uint32_t left = static_cast<uint32_t>(out.nodes.size());
        out.nodes.push_back(GpuBvhNode{});
        out.nodes.push_back(GpuBvhNode{});
        out.nodes[w.node].leftFirst = left;          // (re-index: push_back may have moved `n`)
        out.nodes[w.node].count     = 0;
        work.push_back({left,     w.first, mid - w.first,             w.depth + 1});
        work.push_back({left + 1, mid,     w.first + w.count - mid,   w.depth + 1});
    }

    out.tris.resize(tris.size());
    for (size_t i = 0; i < tris.size(); ++i)
    {
        GpuTri g{};
        const Vec3 e1 = tris[i].v1 - tris[i].v0, e2 = tris[i].v2 - tris[i].v0;
        for (int a = 0; a < 3; ++a) { g.v0[a] = tris[i].v0[a]; g.e1[a] = e1[a]; g.e2[a] = e2[a]; }
        out.tris[i] = g;
    }
    return out;
}

MeshBvh MakePlaceholder()
{
    MeshBvh m;
    GpuTri t{};
    t.v0[0] = 1000.0f; t.v0[1] = 1000.0f; t.v0[2] = 1000.0f;
    t.e1[0] = 1e-3f; t.e2[1] = 1e-3f;
    m.tris.push_back(t);
    GpuBvhNode n{};
    for (int a = 0; a < 3; ++a) { n.bmin[a] = 999.0f; n.bmax[a] = 1001.0f; }
    n.leftFirst = 0; n.count = 1;
    m.nodes.push_back(n);
    return m;
}

float IntersectSegment(const MeshBvh& bvh, const Vec3& p0, const Vec3& p1, Vec3* normalOut)
{
    if (bvh.nodes.empty()) return 2.0f;
    const Vec3 d = p1 - p0, invD = SafeInverse(d);
    float best = 1.0f;
    bool  hit  = false;
    uint32_t bestTri = 0;

    std::array<uint32_t, 64> stack;
    int sp = 0;
    stack[sp++] = 0;
    while (sp > 0)
    {
        const GpuBvhNode& n = bvh.nodes[stack[--sp]];
        if (!HitBox(n, p0, invD, best)) continue;
        if (n.count > 0)
        {
            for (uint32_t i = n.leftFirst; i < n.leftFirst + n.count; ++i)
            {
                float t;
                if (HitTri(bvh.tris[i], p0, d, best, t)) { best = t; hit = true; bestTri = i; }
            }
        }
        else if (sp + 2 <= static_cast<int>(stack.size()))
        {
            stack[sp++] = n.leftFirst;
            stack[sp++] = n.leftFirst + 1;
        }
    }
    if (!hit) return 2.0f;
    if (normalOut)
    {
        const GpuTri& tr = bvh.tris[bestTri];
        *normalOut = glm::normalize(glm::cross(Vec3(tr.e1[0], tr.e1[1], tr.e1[2]), Vec3(tr.e2[0], tr.e2[1], tr.e2[2])));
    }
    return best;
}

float IntersectSegmentBruteForce(const MeshBvh& bvh, const Vec3& p0, const Vec3& p1)
{
    const Vec3 d = p1 - p0;
    float best = 1.0f;
    bool  hit  = false;
    for (const GpuTri& tr : bvh.tris)
    {
        float t;
        if (HitTri(tr, p0, d, best, t)) { best = t; hit = true; }
    }
    return hit ? best : 2.0f;
}

} // namespace bhr::mesh
