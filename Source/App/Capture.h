#pragma once

// App/Capture.h - the window and the capture: borderless full screen (F11), the main menu's
// display choice, and saving the picture on screen (the quick screenshot, BHR_SHOT).

#include "App/State/ExportSettings.h"

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace bhr {

class  Camera;
class  GpuPostChain;
struct LiveView;
class  Renderer;
class  TileRenderer;
class  Timeline;
struct BlackHoleParams;
struct TimelineTelemetry;
class  Window;
struct StartupUI;
struct WindowPacing;
struct WindowStart;
enum class RenderMode : int;   // App/State/RenderJob.h

// Borderless full screen on the monitor the window is mostly on, and back to where it was.
void ToggleFullscreen(WindowPacing& pacing, Window& window);
// The interactive window at start-up: the remembered windowed size, then full screen if so.
void StartWindow(WindowPacing& pacing, Window& window, const WindowStart& start);
// The main menu's display choice (StartupUI::display, App/Ui/DisplayChoices.h), applied once.
void ApplyDisplayChoice(WindowPacing& pacing, Window& window, StartupUI& startup);

// One beauty part (scene-linear R G B half from RGBA16F, alpha dropped) with the metadata
// block (exr::MetadataAttributes); false on an empty image (a failed readback) or a write error.
[[nodiscard]] bool WriteLinearExr(const std::string& path, uint32_t w, uint32_t h, const std::vector<uint16_t>& rgba,
                                  const std::string& metadata);
// The scene-linear source of the picture on screen as an EXR (ShownLinearImage,
// App/FrameView.h): one beauty part with the metadata block; never a graded or debug image.
[[nodiscard]] bool SaveShownView(Renderer& renderer, const TileRenderer& tile, RenderMode shown,
                                 const std::string& path, const std::string& metadata);
// The parameter block embedded in every saved EXR: exposure, bloom, the traced body, the
// camera pose and basis, the timeline sample's telemetry (tm, may be null) and subject.
[[nodiscard]] nlohmann::json CaptureMetadata(const Camera& camera, const BlackHoleParams& body, const TileRenderer& tile,
                                             const Timeline& timeline, const TimelineTelemetry* tm, double sampleTime);
// The display-referred picture on screen, the input of a display picture file
// (Assets/ImageWrite.h): linear Rec.709, 1.0 = paper white, highlights up to the output's
// headroom. The shown post chain's image, else in the full render its composite (or CPU
// grade, or debug view), else the preview's linear image through the display transform
// (exposure and Reinhard, App/State/ExportSettings.h) on the CPU.
struct ShownPictureSource
{
    Renderer&           renderer;
    const TileRenderer& tile;
    const GpuPostChain* shownPost;   // LiveView::shownPost
    RenderMode          shown;
    float               headroom;    // the output's (LiveView::output.headroom)
};
// Reads the picture back and writes it to `path`; "" or the error.
[[nodiscard]] std::string SaveShownPicture(const ShownPictureSource& src, const std::string& path,
                                           const image::PictureOptions& options);
// Paper white and peak of the desktop's HDR output, or nothing on an SDR output and in VR.
[[nodiscard]] std::optional<HdrDisplayLevels> HdrOutputLevels(const Renderer& renderer, const LiveView& live, bool vrActive);
// A render job's display picture beside its EXR (HeadlessRequest::picture: --format ...);
// true when none is asked for. The picture is the full render's composite.
[[nodiscard]] bool WriteJobPicture(const std::optional<PictureExportSettings>& picture, const ShownPictureSource& src,
                                   const std::string& exrPath);
// The fast screenshot (F12) into screenshots/: the display picture (`options`) and the
// scene-linear EXR beside it, same stem; returns the toast text.
[[nodiscard]] std::string QuickScreenshot(const ShownPictureSource& src, const image::PictureOptions& options,
                                          const std::string& metadata);

} // namespace bhr
