// Window and capture: borderless full screen (F11), the display choice and the quick screenshot.

#include "App/Capture.h"
#include "App/Frame/DisplayOutput.h"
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
#include "Assets/RenderExr.h"
#include "PostProcessCore/DisplayEncode.h"
#include "PostProcessGpu/GpuPostChain.h"
#include "App/Ui/UiHelpers.h"
#include "Utils/Log.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <fmt/format.h>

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

void StartWindow(WindowPacing& pacing, Window& window, const WindowStart& start)
{
    if (start.size)
    {
        glfwSetWindowSize(window.GetHandle(), start.size->width, start.size->height);
        pacing.windowed.w = start.size->width;
        pacing.windowed.h = start.size->height;
    }
    if (start.fullscreen && !pacing.fullscreen)
        ToggleFullscreen(pacing, window);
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

bool WriteLinearExr(const std::string& path, uint32_t w, uint32_t h, const std::vector<uint16_t>& rgba,
                    const std::string& metadata)
{
    if (rgba.empty())   // the readback failed
        return false;
    exr::TraceTargets t;
    t.width = static_cast<int>(w);
    t.height = static_cast<int>(h);
    t.color = rgba;
    const exr::RenderExr image(t, {.dataLayers = false});
    const std::string err = exr::WriteExr(path, t.width, t.height, image.Parts(exr::MetadataAttributes(metadata)));
    if (!err.empty()) LOG_ERROR("EXR export failed: {}", err);
    return err.empty();
}

bool SaveShownView(Renderer& renderer, const TileRenderer& tile, RenderMode shown, const std::string& path,
                   const std::string& metadata)
{
    uint32_t w = 0, h = 0;
    std::vector<uint16_t> px;
    switch (ShownLinearImage(shown))
    {
    case ShownImage::FullRenderHdr:
    {
        // The full render's own HDR image: the display image holds its tone-mapped composite.
        const VkExtent2D ext = tile.GetExtent();
        w = ext.width;
        h = ext.height;
        px = renderer.ReadbackImageRGBA16F(tile.GetHdrColorImage(), w, h);
        break;
    }
    case ShownImage::SharedHdr:
        px = renderer.ReadbackStorageImageRGBA16F(w, h);
        break;
    }
    const bool ok = WriteLinearExr(path, w, h, px, metadata);
    if (ok) LOG_INFO("EXR exported: {} ({}x{}, scene-linear)", path, w, h);
    else    LOG_INFO("EXR export FAILED: {}", path);
    return ok;
}

std::string SaveShownPicture(const ShownPictureSource& src, const std::string& path, const image::PictureOptions& options)
{
    uint32_t w = 0, h = 0;
    std::vector<uint16_t> px;
    bool linearPreview = false;
    if (src.shownPost != nullptr)
    {
        // A graded view: the chain's own image, display-referred already.
        const VkExtent2D ext = src.renderer.GetRenderExtent();
        w = ext.width;
        h = ext.height;
        px = src.renderer.ReadbackImageRGBA16F(src.shownPost->GetOutputImage(), w, h);
    }
    else
    {
        // The full render's composite (or CPU grade, or debug view) is display-referred; the
        // preview's and the sky view's image is linear and gets the display transform here.
        px = src.renderer.ReadbackStorageImageRGBA16F(w, h);
        linearPreview = src.shown != RenderMode::Full;
    }
    if (px.empty())
        return "the GPU readback failed";
    std::vector<float> rgba = image::HalfToFloat({reinterpret_cast<const geo::Half4*>(px.data()), px.size() / 4});
    if (linearPreview)
        ApplyExposureReinhard(rgba, src.tile.GetExposureEV(), src.headroom);
    const image::LinearImageView view{.width = static_cast<int>(w), .height = static_cast<int>(h), .channels = 4,
                                      .pixels = rgba};
    std::string err = image::WritePicture(path, view, options);
    if (err.empty()) LOG_INFO("Picture exported: {} ({}x{}, {})", path, w, h, Describe(options));
    else             LOG_ERROR("Picture export failed: {}", err);
    return err;
}

std::optional<HdrDisplayLevels> HdrOutputLevels(const Renderer& renderer, const LiveView& live, bool vrActive)
{
    if (vrActive || !IsHdr(renderer.GetOutputMode()))
        return std::nullopt;
    const DisplaySettings s = EffectiveDisplaySettings(live.set.display);
    const float paper = PaperWhiteNits(s, live.output.display ? &*live.output.display : nullptr);
    // The peak the picture was tone mapped to: paper white times the output's headroom.
    return HdrDisplayLevels{.paperWhiteNits = paper, .peakNits = paper * std::max(1.0f, live.output.headroom)};
}

bool WriteJobPicture(const std::optional<PictureExportSettings>& picture, const ShownPictureSource& src,
                     const std::string& exrPath)
{
    if (!picture)
        return true;
    const image::PictureOptions o = PictureOptionsFor(*picture);
    return SaveShownPicture(src, image::PicturePathBeside(exrPath, o.format), o).empty();
}

// Fast screenshot: the picture on screen now as a display file, plus its scene-linear source
// (the realtime preview, or the full render as far as it has got) as an EXR, same stem.
std::string QuickScreenshot(const ShownPictureSource& src, const image::PictureOptions& options, const std::string& metadata)
{
    const std::string exrPath = ResolveOutPath("", "screenshots", "_view.exr");
    const std::string picPath = image::PicturePathBeside(exrPath, options.format);
    EnsureParentDir(exrPath);
    const std::string picErr = SaveShownPicture(src, picPath, options);
    const bool exrOk = SaveShownView(src.renderer, src.tile, src.shown, exrPath, metadata);
    if (picErr.empty() && exrOk)
    {
        LOG_INFO("Screenshot: {} + {}", picPath, exrPath);
        return fmt::format("Saved {} ({}) and {}", picPath, Describe(options), exrPath);
    }
    LOG_ERROR("Screenshot failed: {} {}", picErr.empty() ? "" : picPath, exrOk ? "" : exrPath);
    if (exrOk) return "Saved " + exrPath + "; could not write " + picPath + ": " + picErr;
    if (picErr.empty()) return "Saved " + picPath + "; could not write " + exrPath;
    return "Could not write " + picPath + " or " + exrPath;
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
