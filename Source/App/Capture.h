#pragma once

// App/Capture.h - the window and the capture: borderless full screen (F11), the main menu's
// display choice, and saving the picture on screen (the quick screenshot, BHR_SHOT).

#include <nlohmann/json_fwd.hpp>

#include <string>

namespace bhr {

class  Camera;
class  Renderer;
class  TileRenderer;
class  Timeline;
struct BlackHoleParams;
struct TimelineTelemetry;
class  Window;
struct LiveView;
struct StartupUI;
struct WindowPacing;
enum class RenderMode : int;   // App/State/RenderJob.h

// Borderless full screen on the monitor the window is mostly on, and back to where it was.
void ToggleFullscreen(WindowPacing& pacing, Window& window);
// The main menu's display choice (StartupUI::display, App/Ui/DisplayChoices.h), applied once.
void ApplyDisplayChoice(WindowPacing& pacing, Window& window, StartupUI& startup);

// The picture on screen as a linear EXR (ShownViewImage, App/FrameView.h): the GPU post chain's
// image when one is shown, the full render's linear HDR image when `shown` is the full render
// in its Normal view, else the display image.
[[nodiscard]] bool SaveShownView(Renderer& renderer, const LiveView& live, const TileRenderer& tile, RenderMode shown,
                                 const std::string& path, const std::string& metadata);
// The parameter block embedded in every saved EXR: exposure, bloom, the traced body, the
// camera pose and basis, the timeline sample's telemetry (tm, may be null) and subject.
[[nodiscard]] nlohmann::json CaptureMetadata(const Camera& camera, const BlackHoleParams& body, const TileRenderer& tile,
                                             const Timeline& timeline, const TimelineTelemetry* tm, double sampleTime);
// The fast screenshot (F12) into screenshots/; returns the toast text.
[[nodiscard]] std::string QuickScreenshot(Renderer& renderer, const LiveView& live, const TileRenderer& tile,
                                          RenderMode shown, const std::string& metadata);

} // namespace bhr
