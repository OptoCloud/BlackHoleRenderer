#include "Platform/OutputMode.h"

#include <algorithm>
#include <array>
#include <cctype>

namespace bhr {

namespace {

struct ModeRow
{
    OutputMode       mode;
    std::string_view name;
    uint32_t         colourSpace;
    std::array<uint32_t, 2> formats;   // in order of preference; 0 = none
};

constexpr std::array kModes{
    ModeRow{OutputMode::Sdr8,    "sdr8 (B8G8R8A8 sRGB)",          vkfmt::kSrgbNonlinear,      {vkfmt::kB8G8R8A8Srgb, 0}},
    ModeRow{OutputMode::Sdr10,   "sdr10 (10-bit sRGB)",           vkfmt::kSrgbNonlinear,      {vkfmt::kA2B10G10R10Unorm, vkfmt::kA2R10G10B10Unorm}},
    ModeRow{OutputMode::Sdr16,   "sdr16 (fp16 sRGB)",             vkfmt::kSrgbNonlinear,      {vkfmt::kR16G16B16A16Sfloat, 0}},
    ModeRow{OutputMode::ScRgb16, "scrgb16 (fp16 scRGB linear)",   vkfmt::kExtendedSrgbLinear, {vkfmt::kR16G16B16A16Sfloat, 0}},
    ModeRow{OutputMode::Hdr10,   "hdr10 (10-bit PQ BT.2020)",     vkfmt::kHdr10St2084,        {vkfmt::kA2B10G10R10Unorm, vkfmt::kA2R10G10B10Unorm}},
};

constexpr const ModeRow& Row(OutputMode m)
{
    for (const ModeRow& r : kModes)
        if (r.mode == m) return r;
    return kModes[0];
}

struct SettingName
{
    OutputModeSetting setting;
    std::string_view  name;
};

constexpr std::array kSettings{
    SettingName{OutputModeSetting::Auto, "auto"},   SettingName{OutputModeSetting::Sdr, "sdr"},
    SettingName{OutputModeSetting::Sdr8, "sdr8"},   SettingName{OutputModeSetting::ScRgb, "scrgb"},
    SettingName{OutputModeSetting::Hdr10, "hdr10"},
};

std::optional<OutputChoice> Try(OutputMode mode, std::span<const SurfaceFormat> formats, std::string reason)
{
    if (const auto surface = FindSurfaceFormat(mode, formats))
        return OutputChoice{mode, *surface, std::move(reason)};
    return std::nullopt;
}

// The deepest SDR swapchain the surface lists; 8-bit sRGB when nothing deeper exists.
OutputChoice BestSdr(std::span<const SurfaceFormat> formats, const std::string& why)
{
    if (auto c = Try(OutputMode::Sdr10, formats, why + "; deepest SDR swapchain listed: 10-bit"))
        return *c;
    if (auto c = Try(OutputMode::Sdr16, formats, why + "; deepest SDR swapchain listed: fp16"))
        return *c;
    OutputChoice c{OutputMode::Sdr8, {vkfmt::kB8G8R8A8Srgb, vkfmt::kSrgbNonlinear}, why + "; no deeper SDR swapchain listed: 8-bit"};
    if (!FindSurfaceFormat(OutputMode::Sdr8, formats))
        c.reason += " (B8G8R8A8 sRGB not listed either: the swapchain builder picks)";
    return c;
}

// scRGB first (the compositor's own format, works windowed), then HDR10.
std::optional<OutputChoice> BestHdr(std::span<const SurfaceFormat> formats, const std::string& why)
{
    if (auto c = Try(OutputMode::ScRgb16, formats, why + ": scRGB fp16"))
        return c;
    return Try(OutputMode::Hdr10, formats, why + ": HDR10 (no scRGB pair listed)");
}

} // namespace

std::string_view ToString(OutputMode m) { return Row(m).name; }

std::string_view ToString(OutputModeSetting s)
{
    for (const SettingName& n : kSettings)
        if (n.setting == s) return n.name;
    return "auto";
}

std::optional<OutputModeSetting> ParseOutputModeSetting(std::string_view s)
{
    std::string lower(s);
    std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (const SettingName& n : kSettings)
        if (n.name == lower) return n.setting;
    return std::nullopt;
}

std::optional<SurfaceFormat> FindSurfaceFormat(OutputMode mode, std::span<const SurfaceFormat> formats)
{
    const ModeRow& row = Row(mode);
    for (const uint32_t format : row.formats)
    {
        if (format == 0) continue;
        const SurfaceFormat want{format, row.colourSpace};
        if (std::ranges::find(formats, want) != formats.end())
            return want;
    }
    return std::nullopt;
}

OutputChoice ChooseOutputMode(OutputModeSetting setting, const DisplayInfo* display,
                              std::span<const SurfaceFormat> formats)
{
    const bool hdrOn = display && display->hdrActive;
    const std::string sdrWhy = !display ? "display unknown, treated as SDR"
                                        : "HDR is not active on " + display->name;
    switch (setting)
    {
        case OutputModeSetting::Sdr8:
            return OutputChoice{OutputMode::Sdr8, {vkfmt::kB8G8R8A8Srgb, vkfmt::kSrgbNonlinear}, "setting sdr8: 8-bit sRGB"};
        case OutputModeSetting::Sdr:
            return BestSdr(formats, "setting sdr");
        case OutputModeSetting::Auto:
            if (!hdrOn)
                return BestSdr(formats, "auto, " + sdrWhy);
            if (auto c = BestHdr(formats, "auto, HDR active on " + display->name))
                return *c;
            return BestSdr(formats, "auto, HDR active but the surface lists no HDR pair");
        case OutputModeSetting::ScRgb:
        case OutputModeSetting::Hdr10:
        {
            const OutputMode want = setting == OutputModeSetting::ScRgb ? OutputMode::ScRgb16 : OutputMode::Hdr10;
            const std::string name(ToString(setting));
            if (!hdrOn)
                return BestSdr(formats, "setting " + name + " but " + sdrWhy);
            if (auto c = Try(want, formats, "setting " + name))
                return *c;
            if (auto c = BestHdr(formats, "setting " + name + " not listed by the surface, fell back to"))
                return *c;
            return BestSdr(formats, "setting " + name + " but the surface lists no HDR pair");
        }
    }
    return BestSdr(formats, "unknown setting");
}

bool OutputModeHysteresis::Feed(const OutputChoice& detected)
{
    if (!m_current)
    {
        m_current = detected;
        return true;
    }
    if (detected.SameOutput(*m_current))
    {
        m_candidate.reset();
        m_candidateCount = 0;
        return false;
    }
    if (m_candidate && m_candidate->SameOutput(detected))
        ++m_candidateCount;
    else
    {
        m_candidate = detected;
        m_candidateCount = 1;
    }
    if (m_candidateCount < m_confirmations)
        return false;
    m_current = std::move(m_candidate);
    m_candidate.reset();
    m_candidateCount = 0;
    return true;
}

} // namespace bhr
