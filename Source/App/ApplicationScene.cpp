// Scene content the user swaps at run time: the imported mesh and the sky. Both replace GPU
// resources the tracers bind, so each ends in HandleResize (Application.cpp).
#include "App/Application.h"
#include "App/AppParts.h"
#include "App/AppUtil.h"
#include "Assets/MeshBvh.h"
#include "FlatSpace/SkyRenderer.h"
#include "Trace/TracedBodyGpu.h"
#include "Utils/Log.h"

#include <array>
#include <exception>
#include <functional>
#include <string>
#include <vector>

namespace bhr {

std::string Application::LoadSceneMesh(const std::string& pathIn)
{
    const std::string path = TrimPath(pathIn);
    try
    {
        const std::vector<Vec3> tris = mesh::LoadMeshTriangles(path);
        const mesh::MeshBvh bvh = mesh::BuildBvh(tris);

        vkDeviceWaitIdle(m_renderer->GetDevice());        // the old buffers may still be in flight
        m_bodyGpu->SetMesh(m_renderer->GetAllocator(), bvh);
        auto& p = TracedBody();
        p.objEnabled = true;
        p.objShape   = 4;
        HandleResize();                                   // rewrites the descriptors onto the new buffers
        m_live->sparse.Invalidate();
        m_tile->Restart();

        LOG_INFO("Scene mesh loaded: {} ({} triangles, {} BVH nodes, depth {})",
                 path, bvh.tris.size(), bvh.nodes.size(), bvh.maxDepth);
        m_gui->files.meshStatus = std::to_string(bvh.tris.size()) + " triangles, " + std::to_string(bvh.nodes.size()) + " BVH nodes";
        return "";
    }
    catch (const std::exception& e)
    {
        LOG_INFO("Scene mesh load FAILED ({}): {}", path, e.what());
        m_gui->files.meshStatus = std::string("FAILED: ") + e.what();
        return e.what();
    }
}

// Every sky change goes through here: wait for the GPU to finish with the old cubemap,
// build the new one with `load` (the procedural sky when it is empty), fall back to the
// procedural sky if loading throws, and re-point every renderer at the result. A loaded
// texture switches the per-ray procedural sky off: it is what the user asked to see.
bool Application::ReloadSky(const std::function<void()>& load, const std::string& what)
{
    VkDevice device = m_renderer->GetDevice();
    vkDeviceWaitIdle(device); // GPU must be done with the old cubemap before Shutdown frees it
    m_sky->Shutdown(device, m_renderer->GetAllocator());
    auto initProcedural = [&] {
        // The generated sky is the physical starfield, drawn per ray: the cubemap is a stub.
        m_sky->Init(device, m_renderer->GetAllocator(), m_renderer->GetGraphicsQueue(), m_renderer->GetQueueFamily(),
                   SkyRenderer::kStubFaceSize);
    };

    bool ok = true;
    try
    {
        if (load) load(); else initProcedural();
        m_gui->sky.lastError.clear();
        TracedBody().skyProcedural = !load;
    }
    catch (const std::exception& e)
    {
        ok = false;
        m_gui->sky.lastError = e.what();
        LOG_INFO("Sky load FAILED ({}): {}", what, e.what());
        initProcedural();   // leave the renderer with a working sky, not a torn-down one
    }

    m_live->skyPass.SetSky(*m_sky);
    HandleResize(); // refreshes SparseRenderer/TileRenderer's sky descriptors too
    return ok;
}

void Application::ReloadSkyProcedural()
{
    ReloadSky(nullptr, "procedural");
}

void Application::ReloadSkyEquirect(const std::string& pathIn)
{
    const std::string path = TrimPath(pathIn);
    if (ReloadSky([&] { m_sky->InitFromFile(m_renderer->GetDevice(), m_renderer->GetAllocator(),
                                           m_renderer->GetGraphicsQueue(), m_renderer->GetQueueFamily(), path); },
                  path))
        PushRecent(m_gui->sky.recentEquirect, path);
}

void Application::ReloadSkyCubeFaces(const std::array<std::string, 6>& facePathsIn)
{
    std::array<std::string, 6> facePaths;
    for (size_t i = 0; i < facePaths.size(); ++i)
        facePaths[i] = TrimPath(facePathsIn[i]);
    if (ReloadSky([&] { m_sky->InitFromCubeFaces(m_renderer->GetDevice(), m_renderer->GetAllocator(),
                                                m_renderer->GetGraphicsQueue(), m_renderer->GetQueueFamily(), facePaths); },
                  "6-face"))
        PushRecent(m_gui->sky.recentCubeFaces, facePaths);
}

void Application::ReloadSkyMergedCube(const std::string& pathIn)
{
    const std::string path = TrimPath(pathIn);
    if (ReloadSky([&] { m_sky->InitFromMergedCube(m_renderer->GetDevice(), m_renderer->GetAllocator(),
                                                 m_renderer->GetGraphicsQueue(), m_renderer->GetQueueFamily(), path); },
                  path))
        PushRecent(m_gui->sky.recentMerged, path);
}

} // namespace bhr
