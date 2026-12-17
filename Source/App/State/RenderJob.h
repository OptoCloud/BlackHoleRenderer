#pragma once

// App/State/RenderJob.h - render modes, full-render quality, and the state of a render job
// (a background still or sequence, started from the GUI or headless from the command line).

#include "App/State/ExportSettings.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

namespace bhr {

enum class RenderMode : int
{
    SkyOnly     = 0,
    Progressive = 1,
    Full        = 2,   // full-quality single-pass render
};

// Draft = the same fp64 tracer with 1 ray per pixel (no supersampling).
enum class FullQuality : int { Draft = 0, Final = 1 };

// What the EXR of a trace holds (docs/Image-Export.md): the beauty part, plus the data part
// (Standard), plus the observer-frame arrival direction in it (Observer); one flat part instead
// of several with singlePart.
enum class DataLayers : std::uint8_t { None, Standard, Observer };
struct ExrLayout
{
    bool       singlePart = false;
    DataLayers dataLayers = DataLayers::Standard;
};

// Headless render, chosen before Application::Run(): the job starts right after Init,
// the window shows only the progress overlay, input is ignored and the app exits when the
// job ends (exit code 0 ok, 2 failed).
struct HeadlessRequest
{
    enum class Kind { None, Still, Sequence } kind = Kind::None;
    std::string out;              // still: .exr path; sequence: output directory
    std::string timeline;         // sequence: required; still: optional pose source
    std::string name = "frame";   // sequence file prefix
    double      time = 0.0;       // still + timeline: time to pose at
    bool        draft = false;    // fp64 draft quality (1 ray/pixel)
    double      duty = 1.0;       // GPU duty cycle (headless default: full speed)
    double      budgetMs = 0.0;   // per-submission trace budget, 0 = default
    unsigned    width = 0;        // --size: OFFSCREEN render size (0 = the window size)
    unsigned    height = 0;
    ExrLayout   exr;              // --single-part, --data-layers
    // --format, --colorspace, --paper-white, --peak: also a display picture beside each EXR
    // (the full render's composite); none by default, the EXR is the product.
    std::optional<PictureExportSettings> picture;
};

// A running background still / sequence.
struct RenderJob
{
    enum class Kind { None, Still, Sequence } kind = Kind::None;
    bool        armed        = false;   // sequence: pose applied for 'frame'
    bool        exitWhenDone = false;
    bool        headless     = false;
    int         frame        = 0;
    int         frameCount   = 1;
    int         framesWritten = 0;
    int         framesSkipped = 0;
    std::string path;                   // still: .exr file; sequence: directory
    std::string name;                   // sequence file prefix
    bool        skipExisting = true;
    RenderMode  restoreMode  = RenderMode::Progressive;
    std::chrono::steady_clock::time_point start{};
    double      frameSecondsSum = 0.0;
    std::chrono::steady_clock::time_point rateClock{};
    uint64_t    ratePixels = 0;
    double      rateEma    = 0.0;       // traced pixels per wall-clock second
    double      gpuMsBase  = 0.0;       // TileRenderer::GetGpuMsTotal() at job start (duty bucket)
};

} // namespace bhr
