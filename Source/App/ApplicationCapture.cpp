// Application: the saved EXR of a finished trace and the metadata block every saved EXR
// carries (the screenshot, render jobs and their sequence frames).

#include "App/Application.h"
#include "App/AppParts.h"
#include "App/Capture.h"
#include "App/ExportMetadata.h"
#include "App/Timeline.h"
#include "Assets/ExrWriter.h"
#include "Assets/RenderExr.h"
#include "Utils/Format.h"
#include "Utils/Log.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

namespace bhr {

namespace {

// The camera's pinhole in world axes (view-matrix rows), for the observer-frame layers.
exr::PinholeCamera Pinhole(const Camera& camera)
{
    const DMat4 invV = glm::inverse(camera.GetViewMatrix());
    const DVec3 right = DVec3(invV[0]), up = DVec3(invV[1]), fwd = -DVec3(invV[2]);
    return {.right = {right.x, right.y, right.z}, .up = {up.x, up.y, up.z}, .forward = {fwd.x, fwd.y, fwd.z},
            .fovY = camera.GetFovY()};
}

} // namespace

// The block embedded in every saved EXR: the scenario (CaptureMetadata) plus the observer,
// ship, forces and time blocks (App/ExportMetadata.h).
nlohmann::json Application::MetadataJson() const
{
    nlohmann::json j = CaptureMetadata(m_scene.camera, TracedBody(), *m_tile, m_timeline, CurrentTelemetry(), m_player.sampleTime);
    j.update(ObserverMetadata(m_scene.camera, TracedBody(), FlightActive() ? &m_flight : nullptr, CurrentTelemetry(),
                              m_player.sampleTime));
    j["params"] = nlohmann::json::parse(Timeline::ParamsToJsonText(TracedBody()), nullptr, false);  // the scenario
    return j;
}

std::string Application::BuildScreenshotMetadata() const
{
    return MetadataJson().dump(2);
}

// A finished trace: read the beauty and the raw data targets straight off the tile buffers
// (one submission, one wait) and write them as the render's EXR (Assets/RenderExr.h): part
// "beauty" (scene-linear R G B half) and part "data" (float32 layers), the metadata on part 0.
// The layout comes from the headless request (--single-part, --data-layers); GUI saves use the
// defaults. Used by render jobs, render mode's Save and BHR_SHOT_RAW. A headless job's display
// picture (HeadlessRequest::picture) is written beside it.
bool Application::WriteCaptureExr(const std::string& path, const std::string& metadata)
{
    const auto     ext = m_renderer->GetRenderExtent();
    const uint32_t w = ext.width, h = ext.height;
    const ExrLayout layout = m_jobs.headless.exr;
#if defined(BHR_NO_DEBUG_LAYERS)
    const bool data = false;
#else
    const bool data = layout.dataLayers != DataLayers::None;
#endif

    const size_t px = static_cast<size_t>(w) * h;
    std::vector<uint16_t> color(px * 4);
    std::vector<uint32_t> hitMask, stepCount, ssaaCount;
    std::vector<float>    closestR, escapeDir;
    std::vector<Renderer::ImageReadback> reads = {{m_tile->GetHdrColorImage(), 8, color.data()}};
    if (data)
    {
        hitMask.resize(px);
        stepCount.resize(px);
        ssaaCount.resize(px);
        closestR.resize(px);
        escapeDir.resize(px * 4);
        reads.push_back({m_tile->GetHitMaskImage(),   4, hitMask.data()});
        reads.push_back({m_tile->GetStepCountImage(), 4, stepCount.data()});
        reads.push_back({m_tile->GetClosestRImage(),  4, closestR.data()});
        reads.push_back({m_tile->GetSsaaCountImage(), 4, ssaaCount.data()});
        reads.push_back({m_tile->GetEscapeDirImage(), 16, escapeDir.data()});   // RGBA32F
    }
    const auto tRead = std::chrono::steady_clock::now();
    if (!m_renderer->ReadbackImages(w, h, reads))   // the GPU readback failed (device lost)
        return false;
    const auto tSave = std::chrono::steady_clock::now();
    m_jobs.lastReadbackMs = std::chrono::duration<double, std::milli>(tSave - tRead).count();

    const exr::TraceTargets targets{static_cast<int>(w), static_cast<int>(h), color, hitMask, stepCount,
                                    closestR, ssaaCount, escapeDir};
    const exr::RenderExr image(targets, {.dataLayers = data,
                                         .observerLayers = data && layout.dataLayers == DataLayers::Observer,
                                         .camera = Pinhole(m_scene.camera)});
    const std::string err = exr::WriteExr(path, targets.width, targets.height,
                                          image.Parts(exr::MetadataAttributes(metadata)), {.singlePart = layout.singlePart});
    if (!err.empty()) LOG_ERROR("EXR write failed: {}", err);
    // A headless job asked for a display picture too (--format, --colorspace): beside the EXR.
    const bool picture = err.empty()
                         && WriteJobPicture(m_jobs.headless.picture, {*m_renderer, *m_tile, nullptr, RenderMode::Full, 1.0f}, path);
    m_jobs.lastSaveMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tSave).count();
    return err.empty() && picture;
}

std::string Application::SequenceFramePath(int frame) const
{
    char file[64];
    FormatTo(file, "_{:05}.exr", frame);
    return (std::filesystem::path(m_jobs.job.path) / (m_jobs.job.name + file)).string();
}

std::string Application::JobMetadata(double timelineTime) const
{
    nlohmann::json j = MetadataJson();
    j["job"] = {
        {"kind",         m_jobs.job.kind == RenderJob::Kind::Sequence ? "sequence" : "still"},
        {"quality",      EffectiveQuality(m_mode, JobActive()) == FullQuality::Draft ? "draft" : "final"},
        {"tracedSsaa",   CurrentTraceSsaa()},
        {"traceSeconds", m_tile->GetTraceSeconds()},
        {"gpu",          m_tile->GetGpuName()},
    };
    if (m_jobs.job.kind == RenderJob::Kind::Sequence)
    {
        j["job"]["frame"]      = m_jobs.job.frame;
        j["job"]["frameCount"] = m_jobs.job.frameCount;
        j["job"]["time"]       = timelineTime;
        j["job"]["fps"]        = m_timeline.fps;
    }
    return j.dump(2);
}

} // namespace bhr
