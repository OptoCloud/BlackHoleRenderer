// Application: the saved EXR of a finished trace and the metadata block every saved EXR
// carries (the screenshot, render jobs and their sequence frames).

#include "App/Application.h"
#include "App/AppParts.h"
#include "App/Capture.h"
#include "Assets/ExrWriter.h"
#include "Utils/Format.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

namespace bhr {

// The parameter block embedded in every saved EXR.
std::string Application::BuildScreenshotMetadata() const
{
    return CaptureMetadata(m_scene.camera, TracedBody(), *m_tile, m_timeline, CurrentTelemetry(), m_player.sampleTime).dump(2);
}

// A finished trace: read every channel's RAW data straight off the tile buffers and pack
// them into ONE multi-layer EXR. Used by render jobs, render mode's Save and the headless
// BHR_SHOT capture when BHR_SHOT_RAW is set.
bool Application::WriteCaptureExr(const std::string& path, const std::string& metadata)
{
    const auto     ext = m_renderer->GetRenderExtent();
    const uint32_t w = ext.width, h = ext.height;

    // Buffers must outlive WriteMultiLayerExr (layers hold raw pointers into them).
    // Every channel is copied in one submission with one wait (was one per channel).
    const size_t px = static_cast<size_t>(w) * h;
    std::vector<uint16_t> color(px * 4);
    std::vector<Renderer::ImageReadback> reads = {
        { m_tile->GetHdrColorImage(), 8, color.data() } };
#if !defined(BHR_NO_DEBUG_LAYERS)
    // Aux/debug channels in their native formats (raw, not the heatmap views).
    std::vector<uint32_t> hitMask(px), stepCount(px), closestR(px) /* float bits */, ssaaCount(px);
    std::vector<uint16_t> escapeDir(px * 4);
    reads.push_back({ m_tile->GetHitMaskImage(),   4, hitMask.data() });
    reads.push_back({ m_tile->GetStepCountImage(), 4, stepCount.data() });
    reads.push_back({ m_tile->GetClosestRImage(),  4, closestR.data() });
    reads.push_back({ m_tile->GetSsaaCountImage(), 4, ssaaCount.data() });
    reads.push_back({ m_tile->GetEscapeDirImage(), 8, escapeDir.data() });
#endif
    const auto tRead = std::chrono::steady_clock::now();
    if (!m_renderer->ReadbackImages(w, h, reads))   // the GPU readback failed (device lost)
        return false;
    const auto tSave = std::chrono::steady_clock::now();
    m_jobs.lastReadbackMs = std::chrono::duration<double, std::milli>(tSave - tRead).count();

    std::vector<ExrLayer> layers;
    layers.push_back({ "", ExrLayer::Format::RGBA16F, color.data() }); // base = linear beauty

    // Post grade, if a current CPU-post result is available.
    std::vector<uint16_t> post;
    if (m_post.cpuEnabled && !m_post.dirty && m_post.cpu.Width() == w && m_post.cpu.Height() == h)
    {
        const uint16_t* o = reinterpret_cast<const uint16_t*>(m_post.cpu.OutputBuffer());
        post.assign(o, o + static_cast<size_t>(w) * h * 4);
        layers.push_back({ "post", ExrLayer::Format::RGBA16F, post.data() });
    }

#if !defined(BHR_NO_DEBUG_LAYERS)
    layers.push_back({ "hitMask",   ExrLayer::Format::R32U,    hitMask.data() });
    layers.push_back({ "stepCount", ExrLayer::Format::R32U,    stepCount.data() });
    layers.push_back({ "closestR",  ExrLayer::Format::R32F,    closestR.data() });
    layers.push_back({ "ssaaCount", ExrLayer::Format::R32U,    ssaaCount.data() });
    layers.push_back({ "escapeDir", ExrLayer::Format::RGBA16F, escapeDir.data() });
#endif

    const bool ok = WriteMultiLayerExr(path, w, h, layers, metadata);
    m_jobs.lastSaveMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tSave).count();
    return ok;
}

std::string Application::SequenceFramePath(int frame) const
{
    char file[64];
    FormatTo(file, "_{:05}.exr", frame);
    return (std::filesystem::path(m_jobs.job.path) / (m_jobs.job.name + file)).string();
}

std::string Application::JobMetadata(double timelineTime) const
{
    nlohmann::json j = CaptureMetadata(m_scene.camera, TracedBody(), *m_tile, m_timeline, CurrentTelemetry(), m_player.sampleTime);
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
