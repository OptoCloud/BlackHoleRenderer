#pragma once

// App/State/DisplaySettings.h - how the desktop window presents (settings file "display",
// Renderer page): the output mode (Platform/OutputMode.h: auto picks HDR only on a monitor
// with HDR active, else the deepest SDR swapchain the surface lists), paper white, peak and
// UI white for HDR, and when the output dither runs. Plus the live state of the output
// decision (the detected monitor, the hysteresis), which App/Frame/DisplayOutput updates
// about once a second. Headless runs and full EXR renders never consult any of this.

#include "Platform/DisplayInfo.h"
#include "Platform/OutputMode.h"

#include <optional>
#include <string>
#include <string_view>

namespace bhr {

// When the output dither (Composite/PreviewDisplay.hlsl) runs.
enum class DitherMode
{
    Auto,   // on 8-bit outputs only (the 8-bit sRGB swapchain, the VR eyes); deeper ones do not band
    On,     // always (in 8-bit steps), also on a deeper swapchain
    Off,
};

[[nodiscard]] std::string_view ToString(DitherMode m);
[[nodiscard]] std::optional<DitherMode> ParseDitherMode(std::string_view s);   // "auto", "on", "off"

struct DisplaySettings
{
    OutputModeSetting mode           = OutputModeSetting::Auto;
    float             paperWhiteNits = 0.0f;   // 0 = the monitor's SDR white level (Windows), else 80
    float             peakNits       = 0.0f;   // 0 = the monitor's reported peak
    float             uiWhite        = 1.0f;   // UI white relative to paper white (HDR)
    DitherMode        dither         = DitherMode::Auto;
};

// Range of the nits settings in the GUI and the settings file (0 = from the monitor).
inline constexpr float kPaperWhiteMax = 1000.0f;
inline constexpr float kPeakNitsMax   = 10000.0f;

// The strength the dither runs at for an output: `strength` (the slider, or BHR_DITHER) when
// the mode lets it, else 0.
[[nodiscard]] float EffectiveDither(float strength, DitherMode mode, bool eightBitOutput);

// Paper white and peak in nits for the encode: the setting, else the monitor's report, else
// 80 nits (the sRGB reference white, Windows' default SDR level) and no peak (0).
[[nodiscard]] float PaperWhiteNits(const DisplaySettings& s, const DisplayInfo* display);
[[nodiscard]] float PeakNits(const DisplaySettings& s, const DisplayInfo* display);

// The environment overrides, read by the caller once per run: BHR_HDR=auto|sdr|sdr8|scrgb|hdr10
// replaces the mode, BHR_PAPER_WHITE and BHR_PEAK_NITS the nits (docs/Environment-Variables.md).
struct DisplayEnv
{
    std::optional<OutputModeSetting> mode;
    std::optional<float>             paperWhiteNits;
    std::optional<float>             peakNits;
};
[[nodiscard]] DisplayEnv ReadDisplayEnv();
[[nodiscard]] DisplaySettings ApplyDisplayEnv(DisplaySettings s, const DisplayEnv& env);

// One line for the HUD: "HDR scRGB fp16, paper white 240 nits" and the like.
[[nodiscard]] std::string OutputStatusLine(OutputMode mode, float paperWhiteNits);

// The output decision between frames (App/Frame/DisplayOutput.cpp).
struct DisplayOutputState
{
    OutputModeHysteresis       hysteresis;
    std::optional<DisplayInfo> display;              // the window's monitor at the last poll
    OutputChoice               choice;               // what the renderer was asked for
    OutputModeSetting          lastSetting = OutputModeSetting::Auto;
    bool                       lastVr      = false;
    bool                       polled      = false;
    double                     nextPoll    = 0.0;    // glfwGetTime seconds
    float                      headroom    = 1.0f;   // peak / paper white of the HDR output in use, else 1
};

} // namespace bhr
