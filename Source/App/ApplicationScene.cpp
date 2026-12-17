// Scene content the user swaps at run time (the imported mesh and the sky) and HandleResize,
// which every such swap and every new render size ends in: it re-binds the tracers.
#include "App/Application.h"
#include "App/AppParts.h"
#include "App/AppUtil.h"
#include "App/Frame/FarProbe.h"
#include "App/Frame/TracerDeps.h"
#include "Assets/MeshBvh.h"
#include "FlatSpace/SkyRenderer.h"
#include "Trace/TracedBodyGpu.h"
#include "Utils/Log.h"
#include "VR/VRSystem.h"

#include <array>
#include <exception>
#include <functional>
#include <string>
#include <vector>

namespace bhr {

void Application::HandleResize(bool sceneChanged)
{
    // The far probe binds the sky cubemap once (a reload frees it): rebuilt on its next use.
    ReleaseFarProbe(*m_farProbe, *m_renderer);
    m_live->skyOnlyDrawn = false;             // the shared target was recreated
    const VkExtent2D ext     = m_renderer->GetRenderExtent();
    const VkExtent2D tileExt = m_tile->GetExtent();
    const bool sameSize = ext.width == tileExt.width && ext.height == tileExt.height;

    // A resize reloads the preview tracer at full size (the unloaded tier re-applies).
    const TracerDeps deps = Tracers();
    const SparseRenderer::InitInfo sinfo = MakeSparseInfo(deps, ext, m_renderer->GetStorageImage(),
                                                          m_renderer->GetStorageImageView(), m_live->previewSinglePrecision);
    m_live->tracerUnloaded = false;

    const TileRenderer::InitInfo tinfo = MakeTileInfo(deps, ext, TracedBody());

    if (!sceneChanged && sameSize)
    {
        // The swapchain was recreated at the SAME size (minimize/restore,
        // display change). Keep the traced frame: only re-point the composite at
        // the new output image. Camera history is kept, so nothing restarts.
        m_tile->RebindOutput(tinfo);
        m_live->sparse.Resize(sinfo);
        m_post.dirty = true;
        InitLivePost();
        if (m_vr->IsActive())
            RefreshVRRenderers();
        LOG_INFO("Swapchain recreated at the same size ({}x{}): kept the traced frame", ext.width, ext.height);
        return;
    }

    m_live->sparse.Resize(sinfo);
    m_tile->Resize(tinfo);
    m_post.cpu.Resize(ext.width, ext.height);
    m_post.dirty = true;
    InitLivePost();
    // Every caller of HandleResize has the device idle and may have replaced the
    // sky / mesh buffers, so the per-eye VR renderers need the same rewrite.
    if (m_vr->IsActive())
        RefreshVRRenderers();
    m_camMotion.havePrev = false;
}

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
