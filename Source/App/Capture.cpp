// Window and capture: borderless full screen (F11), the display choice and the quick screenshot.

#include "App/Capture.h"
#include "App/FrameView.h"
#include "App/State/LiveView.h"
#include "App/State/WindowPacing.h"
#include "App/Ui/DisplayChoices.h"
#include "App/Ui/UiState.h"
#include "Platform/Window.h"
#include "Renderer/Renderer.h"
#include "App/Timeline.h"
#include "BlackHole/BlackHoleParams.h"
#include "Trace/TileRenderer.h"
#include "View/Camera.h"

#include <nlohmann/json.hpp>
#include "Assets/ExrWriter.h"
#include "App/Ui/UiHelpers.h"
#include "Utils/Log.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace bhr {

void ToggleFullscreen(WindowPacing& pacing, Window& window)
{
    GLFWwindow* win = window.GetHandle();
    if (!pacing.fullscreen)
    {
        glfwGetWindowPos(win, &pacing.windowed.x, &pacing.windowed.y);
        glfwGetWindowSize(win, &pacing.windowed.w, &pacing.windowed.h);
        // The monitor the window is mostly on.
        int count = 0;
        GLFWmonitor** mons = glfwGetMonitors(&count);
        GLFWmonitor* best = glfwGetPrimaryMonitor();
        long bestArea = -1;
        for (int i = 0; i < count; ++i)
        {
            int mx = 0, my = 0;
            glfwGetMonitorPos(mons[i], &mx, &my);
            const GLFWvidmode* vm = glfwGetVideoMode(mons[i]);
            if (!vm) continue;
            const long ox = std::max(0, std::min(pacing.windowed.x + pacing.windowed.w, mx + vm->width) - std::max(pacing.windowed.x, mx));
            const long oy = std::max(0, std::min(pacing.windowed.y + pacing.windowed.h, my + vm->height) - std::max(pacing.windowed.y, my));
            if (ox * oy > bestArea) { bestArea = ox * oy; best = mons[i]; }
        }
        const GLFWvidmode* mode = best ? glfwGetVideoMode(best) : nullptr;
        if (!mode) return;
        int mx = 0, my = 0;
        glfwGetMonitorPos(best, &mx, &my);
        glfwSetWindowAttrib(win, GLFW_DECORATED, GLFW_FALSE);
        glfwSetWindowMonitor(win, nullptr, mx, my, mode->width, mode->height, GLFW_DONT_CARE);
        pacing.fullscreen = true;
    }
    else
    {
        glfwSetWindowAttrib(win, GLFW_DECORATED, GLFW_TRUE);
        glfwSetWindowMonitor(win, nullptr, pacing.windowed.x, pacing.windowed.y, pacing.windowed.w, pacing.windowed.h, GLFW_DONT_CARE);
        // Getting the frame back makes Windows pick a size of its own; state ours again.
        glfwSetWindowSize(win, pacing.windowed.w, pacing.windowed.h);
        glfwSetWindowPos(win, pacing.windowed.x, pacing.windowed.y);
        pacing.fullscreen = false;
    }
}

void ApplyDisplayChoice(WindowPacing& pacing, Window& window, StartupUI& startup)
{
    const DisplayChoice& c = kDisplays[static_cast<size_t>(std::clamp(startup.display, 0, static_cast<int>(kDisplays.size()) - 1))];
    if (c.w == 0)
        return;
    GLFWwindow* win = window.GetHandle();
    GLFWmonitor* mon = glfwGetPrimaryMonitor();
    const GLFWvidmode* mode = mon ? glfwGetVideoMode(mon) : nullptr;
    int mx = 0, my = 0;
    if (mon) glfwGetMonitorPos(mon, &mx, &my);
    if (c.w < 0)
    {
        if (!mode) return;
        if (!pacing.fullscreen)
        {
            glfwGetWindowPos(win, &pacing.windowed.x, &pacing.windowed.y);
            glfwGetWindowSize(win, &pacing.windowed.w, &pacing.windowed.h);
        }
        glfwSetWindowAttrib(win, GLFW_DECORATED, GLFW_FALSE);
        glfwSetWindowMonitor(win, nullptr, mx, my, mode->width, mode->height, GLFW_DONT_CARE);
        pacing.fullscreen = true;
    }
    else
    {
        glfwSetWindowAttrib(win, GLFW_DECORATED, GLFW_TRUE);
        const int x = mode ? mx + std::max(0, (mode->width - c.w) / 2) : 60;
        const int y = mode ? my + std::max(30, (mode->height - c.h) / 2) : 60;
        glfwSetWindowMonitor(win, nullptr, x, y, c.w, c.h, GLFW_DONT_CARE);
        glfwSetWindowSize(win, c.w, c.h);
        glfwSetWindowPos(win, x, y);
        pacing.fullscreen = false;
    }
    startup.display = 0;   // applied; "keep" from now on
}

bool SaveShownView(Renderer& renderer, const LiveView& live, const TileRenderer& tile, RenderMode shown,
                   const std::string& path, const std::string& metadata)
{
    const bool normalView = tile.GetDebugView() == TileRenderer::DebugView::Normal;
    switch (ShownViewImage(live.shownPost != nullptr, shown, normalView))
    {
    case ShownImage::PostChain:
    {
        const auto ext = renderer.GetRenderExtent();
        const std::vector<uint16_t> px = renderer.ReadbackImageRGBA16F(live.shownPost->GetOutputImage(), ext.width, ext.height);
        const std::vector<ExrLayer> layers = {{"", ExrLayer::Format::RGBA16F, px.data()}};
        return !px.empty() && WriteMultiLayerExr(path, ext.width, ext.height, layers, metadata);
    }
    case ShownImage::FullRenderHdr:
    {
        // The full render's own HDR image: the display image holds its tone-mapped composite.
        const VkExtent2D ext = tile.GetExtent();
        const std::vector<uint16_t> px = renderer.ReadbackImageRGBA16F(tile.GetHdrColorImage(), ext.width, ext.height);
        const std::vector<ExrLayer> layers = {{"", ExrLayer::Format::RGBA16F, px.data()}};
        const bool ok = !px.empty() && WriteMultiLayerExr(path, ext.width, ext.height, layers, metadata);
        if (ok) LOG_INFO("EXR exported: {} ({}x{}, full render, linear)", path, ext.width, ext.height);
        else    LOG_INFO("EXR export FAILED: {}", path);
        return ok;
    }
    case ShownImage::Display:
        break;
    }
    // The shared HDR image (linear for the preview and the sky-only view).
    uint32_t w = 0, h = 0;
    const std::vector<uint16_t> px = renderer.ReadbackStorageImageRGBA16F(w, h);
    const std::vector<ExrLayer> layers = {{"", ExrLayer::Format::RGBA16F, px.data()}};
    const bool ok = !px.empty() && WriteMultiLayerExr(path, w, h, layers, metadata);   // empty: the readback failed
    if (ok) LOG_INFO("EXR exported: {} ({}x{})", path, w, h);
    else    LOG_INFO("EXR export FAILED: {}", path);
    return ok;
}

// Fast screenshot: the picture on screen now (the realtime preview, with its post FX
// when they are on; or the full render as far as it has got), as a linear EXR.
std::string QuickScreenshot(Renderer& renderer, const LiveView& live, const TileRenderer& tile, RenderMode shown,
                            const std::string& metadata)
{
    const std::string path = ResolveOutPath("", "screenshots", "_view.exr");
    EnsureParentDir(path);
    const bool ok = SaveShownView(renderer, live, tile, shown, path, metadata);
    if (ok) LOG_INFO("Screenshot: {}", path);
    else    LOG_ERROR("Screenshot failed: {}", path);
    return ok ? "Saved " + path : "Could not write " + path;
}

// The parameter block embedded in every saved EXR.
nlohmann::json CaptureMetadata(const Camera& camera, const BlackHoleParams& p, const TileRenderer& tile,
                               const Timeline& timeline, const TimelineTelemetry* tm, double sampleTime)
{
    const DVec3 pos = camera.GetWorldPosition();
    const DVec3 fwd = camera.GetForward();
    const DQuat q   = camera.GetOrientation();

    nlohmann::json j = {
        {"renderer",   "BlackHole Renderer"},
        {"exposureEV", tile.GetExposureEV()},
        {"bloom",      tile.GetBloomIntensity()},
        {"blackHole", {
            {"mass",            p.mass},
            {"spin",            p.spin},
            {"spinPerMass",     p.mass != 0.0 ? p.spin / p.mass : 0.0},
            {"influenceMul",    p.influenceMul},
            {"influenceRadius", p.InfluenceRadius()},
            {"stepSize",        p.stepSize},
            {"maxSteps",        p.maxSteps},
            {"ssaa",            p.ssaaSamples},
            {"diskEnabled",     p.diskEnabled},
            {"diskInner",       p.diskInnerRadius},
            {"diskOuter",       p.diskOuterRadius},
            {"photonRingGain",  p.photonRingGain},
            {"diskThickness",   p.diskThickness},
            {"diskScattering",  p.diskScattering},
            {"cameraHover",     p.cameraHover},
            {"cameraVelocityBlend", p.cameraVelocityBlend},
            // Blend actually applied (0 when there is no 4-velocity for this pose).
            {"cameraVelocityApplied", ToGpu(p).diskLook3.z},
            {"horizon",         p.OuterHorizon()},
            {"isco",            p.IscoRadius()},
        }},
        {"camera", {
            {"position", {pos.x, pos.y, pos.z}},
            {"forward",  {fwd.x, fwd.y, fwd.z}},
            {"orientation", {{"w", q.w}, {"x", q.x}, {"y", q.y}, {"z", q.z}}},
        }},
    };
    {
        // World-space camera basis (view-matrix rows) + vertical FOV: enough for a post step to
        // project a world direction d to the screen: x_ndc = (d.right / d.forward) / (tan(fovY/2) * aspect),
        // y_ndc = (d.up / d.forward) / tan(fovY/2), aspect = width / height of the image.
        const DMat4 invV = glm::inverse(camera.GetViewMatrix());
        const DVec3 right = DVec3(invV[0]), up = DVec3(invV[1]), viewFwd = -DVec3(invV[2]);
        auto& c = j["camera"];
        c["basisForward"] = {viewFwd.x, viewFwd.y, viewFwd.z};
        c["basisRight"]   = {right.x, right.y, right.z};
        c["basisUp"]      = {up.x, up.y, up.z};
        c["fovY"]         = camera.GetFovY();   // radians, vertical
        c["fovYDeg"]      = camera.GetFovY() * 180.0 / PI;
    }
    if (tm)
    {
        // The timeline file's own telemetry block, plus the sample time.
        nlohmann::json t = TelemetryToJson(*tm);
        t["time"] = sampleTime;
        j["telemetry"] = std::move(t);
    }
    if (timeline.subject.valid)
        j["subject"] = SubjectToJson(timeline.subject);
    return j;
}

} // namespace bhr
