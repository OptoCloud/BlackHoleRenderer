#pragma once

// Platform/OutputMode.h - which swapchain format the desktop window should present in,
// decided from the user's setting, the monitor (Platform/DisplayInfo.h) and the format /
// colour space pairs the Vulkan surface lists. Pure functions, no OS or Vulkan calls, so
// the tests drive every branch.
//
// The rule: HDR output only when the monitor has HDR active; on every other display a
// deeper SDR swapchain (10-bit, then fp16) when the surface lists one, 8-bit sRGB (the
// historical path) only as the last fallback. A deeper swapchain is the fix for banding;
// dither is the fallback for when only 8 bits exist. Headless renders never get here:
// they write scene-linear EXR and never query the display.

#include "Platform/DisplayInfo.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace bhr {

// VkFormat and VkColorSpaceKHR values, so this header needs no Vulkan (the tests check
// them against vulkan_core.h).
namespace vkfmt {
inline constexpr uint32_t kB8G8R8A8Unorm       = 44;
inline constexpr uint32_t kB8G8R8A8Srgb        = 50;
inline constexpr uint32_t kA2R10G10B10Unorm    = 58;
inline constexpr uint32_t kA2B10G10R10Unorm    = 64;
inline constexpr uint32_t kR16G16B16A16Sfloat  = 97;
inline constexpr uint32_t kSrgbNonlinear       = 0;            // VK_COLOR_SPACE_SRGB_NONLINEAR_KHR
inline constexpr uint32_t kExtendedSrgbLinear  = 1000104002;   // VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT
inline constexpr uint32_t kHdr10St2084         = 1000104008;   // VK_COLOR_SPACE_HDR10_ST2084_EXT
} // namespace vkfmt

// One entry of vkGetPhysicalDeviceSurfaceFormatsKHR.
struct SurfaceFormat
{
    uint32_t format      = 0;   // VkFormat
    uint32_t colourSpace = 0;   // VkColorSpaceKHR
    bool operator==(const SurfaceFormat&) const = default;
};

// The user's choice (setting or override). Auto is the default.
enum class OutputModeSetting
{
    Auto,    // HDR (scRGB, then HDR10) when the monitor has HDR on, else the deepest SDR
    Sdr,     // never HDR; still the deepest SDR swapchain listed
    Sdr8,    // the historical 8-bit sRGB swapchain (for comparisons)
    ScRgb,   // scRGB fp16 if the monitor has HDR on and the surface lists it
    Hdr10,   // HDR10 PQ 10-bit if the monitor has HDR on and the surface lists it
};

enum class OutputMode
{
    Sdr8,     // B8G8R8A8_SRGB, SRGB_NONLINEAR (today's swapchain)
    Sdr10,    // A2B10G10R10 (or A2R10G10B10) UNORM, SRGB_NONLINEAR
    Sdr16,    // R16G16B16A16_SFLOAT, SRGB_NONLINEAR
    ScRgb16,  // R16G16B16A16_SFLOAT, EXTENDED_SRGB_LINEAR (HDR, 1.0 = 80 nits)
    Hdr10,    // A2B10G10R10 (or A2R10G10B10) UNORM, HDR10_ST2084 (HDR, PQ)
};

[[nodiscard]] constexpr bool IsHdr(OutputMode m) { return m == OutputMode::ScRgb16 || m == OutputMode::Hdr10; }

struct OutputChoice
{
    OutputMode    mode = OutputMode::Sdr8;
    SurfaceFormat surface{vkfmt::kB8G8R8A8Srgb, vkfmt::kSrgbNonlinear};
    std::string   reason;

    // Equal when mode and surface match (the reason is only for the log).
    [[nodiscard]] bool SameOutput(const OutputChoice& o) const { return mode == o.mode && surface == o.surface; }
};

[[nodiscard]] std::string_view ToString(OutputMode m);
[[nodiscard]] std::string_view ToString(OutputModeSetting s);
// "auto", "sdr", "sdr8", "scrgb", "hdr10" (case-insensitive); nullopt otherwise.
[[nodiscard]] std::optional<OutputModeSetting> ParseOutputModeSetting(std::string_view s);

// The surface pair a mode needs, if the list has it (for 10-bit modes A2B10G10R10 first).
[[nodiscard]] std::optional<SurfaceFormat> FindSurfaceFormat(OutputMode mode, std::span<const SurfaceFormat> formats);

// Decides the output. display is nullptr when the monitor is unknown (treated as SDR).
// Sdr8 is the last fallback and is returned even when the list lacks its pair (the
// swapchain builder then picks its own).
[[nodiscard]] OutputChoice ChooseOutputMode(OutputModeSetting setting, const DisplayInfo* display,
                                            std::span<const SurfaceFormat> formats);

// Flap guard: a new detection result must be seen `confirmations` times in a row before
// it replaces the current one, so dragging a window across a monitor edge or a transient
// query result does not recreate the swapchain back and forth. The first result is taken
// at once (start-up).
class OutputModeHysteresis
{
public:
    explicit OutputModeHysteresis(int confirmations = 2) : m_confirmations(confirmations < 1 ? 1 : confirmations) {}

    // Feeds one detection; true when the current choice changed (including the first).
    bool Feed(const OutputChoice& detected);
    [[nodiscard]] const std::optional<OutputChoice>& Current() const { return m_current; }

private:
    int m_confirmations;
    std::optional<OutputChoice> m_current;
    std::optional<OutputChoice> m_candidate;
    int m_candidateCount = 0;
};

} // namespace bhr
