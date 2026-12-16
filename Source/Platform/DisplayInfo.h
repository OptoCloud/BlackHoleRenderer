#pragma once

// Platform/DisplayInfo.h - what the OS says about each monitor: HDR on or off, its colour
// space, luminance range and SDR white level. Windows asks DXGI (IDXGIOutput6::GetDesc1)
// and DisplayConfig (SDR white level, advanced colour); other platforms report nothing, so
// every caller falls back to SDR.
//
// The Vulkan surface format list only says which swapchain formats are possible, not
// whether HDR is on: some drivers list the HDR10 and scRGB pairs with Windows HDR off. HDR
// is decided from this module; the surface list only checks that a mode can be built
// (Platform/OutputMode.h).
//
// No OS headers here: the COM and DXGI types stay inside DisplayInfo.cpp.

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bhr {

// A desktop rectangle in virtual-screen pixels, right and bottom exclusive.
struct DisplayRect
{
    int left   = 0;
    int top    = 0;
    int right  = 0;
    int bottom = 0;

    [[nodiscard]] constexpr int Width() const { return right - left; }
    [[nodiscard]] constexpr int Height() const { return bottom - top; }
    bool operator==(const DisplayRect&) const = default;
};

// One monitor (a DXGI output on Windows). Plain data; zero means "not reported".
struct DisplayInfo
{
    // The colour space the OS composes this output in (DXGI_OUTPUT_DESC1::ColorSpace).
    enum class ColourSpace
    {
        Unknown,        // not reported (no DXGI 1.6, or not Windows)
        SrgbNonlinear,  // G22 P709: SDR, including advanced-colour SDR
        Hdr10St2084,    // G2084 P2020: Windows HDR is on
        ScRgbLinear,    // G10 P709
        Other,
    };

    std::string name;           // monitor name, else the GDI device name
    std::string deviceName;     // GDI device name, e.g. \\.\DISPLAY1
    std::string adapter;        // the GPU driving it
    ColourSpace colourSpace = ColourSpace::Unknown;
    bool        hdrActive   = false;   // Windows HDR is on for this monitor
    // DisplayConfig advanced colour (Windows 10 1709+); nullopt when not reported.
    std::optional<bool> advancedColourSupported;
    std::optional<bool> advancedColourEnabled;
    float peakNits          = 0.0f;   // MaxLuminance (EDID, often optimistic)
    float fullFramePeakNits = 0.0f;   // MaxFullFrameLuminance
    float minNits           = 0.0f;   // MinLuminance
    float sdrWhiteNits      = 0.0f;   // Windows "SDR content brightness" (paper white)
    int   bitsPerColour     = 0;      // DXGI_OUTPUT_DESC1::BitsPerColor
    DisplayRect desktop;              // position on the virtual desktop
};

[[nodiscard]] std::string_view ToString(DisplayInfo::ColourSpace cs);

// Every attached monitor. Empty when nothing can be queried (no outputs on a headless CI
// machine, not Windows, or a failing call: those log one warning per process). Never throws.
// Each call creates a DXGI factory: call it on a display change or about once a second, not
// every frame.
[[nodiscard]] std::vector<DisplayInfo> EnumerateDisplays();

// The monitor a window is on: nativeWindowHandle is an HWND on Windows. nullopt when it
// cannot be told (no handle, not Windows, nothing enumerated).
[[nodiscard]] std::optional<DisplayInfo> DisplayForWindow(void* nativeWindowHandle);

// Pure: the display holding the window's centre, else the one it overlaps most (as the
// compositor decides which monitor a straddling window belongs to); nullptr when it
// touches none.
[[nodiscard]] const DisplayInfo* DisplayForRect(std::span<const DisplayInfo> displays, DisplayRect window);

// Pure: the --display-info table, one block per display ("no displays reported" when empty).
[[nodiscard]] std::string FormatDisplayTable(std::span<const DisplayInfo> displays);

} // namespace bhr
