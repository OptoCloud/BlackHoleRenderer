#include "Platform/DisplayInfo.h"
#include "Utils/Log.h"

#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <atomic>
#include <cstdint>

#ifdef _WIN32
#include <windows.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#endif

namespace bhr {

std::string_view ToString(DisplayInfo::ColourSpace cs)
{
    using CS = DisplayInfo::ColourSpace;
    switch (cs)
    {
        case CS::SrgbNonlinear: return "sRGB (SDR)";
        case CS::Hdr10St2084:   return "HDR10 (ST 2084, BT.2020)";
        case CS::ScRgbLinear:   return "scRGB (linear)";
        case CS::Other:         return "other";
        case CS::Unknown:       break;
    }
    return "unknown";
}

const DisplayInfo* DisplayForRect(std::span<const DisplayInfo> displays, DisplayRect window)
{
    const auto contains = [](const DisplayRect& r, int64_t x, int64_t y) {
        return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
    };
    const int64_t cx = (int64_t{window.left} + window.right) / 2;
    const int64_t cy = (int64_t{window.top} + window.bottom) / 2;
    for (const DisplayInfo& d : displays)
        if (contains(d.desktop, cx, cy))
            return &d;

    const DisplayInfo* best = nullptr;
    int64_t bestArea = 0;
    for (const DisplayInfo& d : displays)
    {
        const int64_t w = int64_t{std::min(d.desktop.right, window.right)} - std::max(d.desktop.left, window.left);
        const int64_t h = int64_t{std::min(d.desktop.bottom, window.bottom)} - std::max(d.desktop.top, window.top);
        if (w > 0 && h > 0 && w * h > bestArea)
        {
            bestArea = w * h;
            best = &d;
        }
    }
    return best;
}

std::string FormatDisplayTable(std::span<const DisplayInfo> displays)
{
    if (displays.empty())
        return "no displays reported (not Windows, no outputs, or the query failed: see the log)\n";

    const auto nits = [](float v) { return v > 0.0f ? fmt::format("{:.4g}", v) : std::string("unknown"); };
    const auto yesNo = [](const std::optional<bool>& v) {
        return v ? std::string(*v ? "yes" : "no") : std::string("unknown");
    };
    std::string out;
    int index = 1;
    for (const DisplayInfo& d : displays)
    {
        out += fmt::format("display {}: {}", index++, d.name.empty() ? std::string("(unnamed)") : d.name);
        if (!d.deviceName.empty() && d.deviceName != d.name) out += fmt::format(" ({})", d.deviceName);
        if (!d.adapter.empty()) out += fmt::format(" on {}", d.adapter);
        out += '\n';
        out += fmt::format("  HDR active:            {}\n", d.hdrActive ? "yes" : "no");
        out += fmt::format("  colour space:          {}\n", ToString(d.colourSpace));
        out += fmt::format("  advanced colour:       supported {}, enabled {}\n",
                           yesNo(d.advancedColourSupported), yesNo(d.advancedColourEnabled));
        out += fmt::format("  peak nits:             {}\n", nits(d.peakNits));
        out += fmt::format("  full-frame peak nits:  {}\n", nits(d.fullFramePeakNits));
        out += fmt::format("  min nits:              {}\n", nits(d.minNits));
        out += fmt::format("  SDR white nits:        {}\n", nits(d.sdrWhiteNits));
        out += fmt::format("  bits per colour:       {}\n",
                           d.bitsPerColour > 0 ? std::to_string(d.bitsPerColour) : std::string("unknown"));
        out += fmt::format("  desktop:               {}x{} at ({}, {})\n",
                           d.desktop.Width(), d.desktop.Height(), d.desktop.left, d.desktop.top);
    }
    return out;
}

namespace {

// One warning per kind of failure per process: a display query that fails once keeps
// failing, and callers may poll.
void WarnOnce(std::atomic<bool>& warned, std::string_view what)
{
    if (!warned.exchange(true))
        LOG_WARN("Display detection: {}; treating the display as SDR / unknown", what);
}

} // namespace

#ifdef _WIN32

namespace {

using Microsoft::WRL::ComPtr;

std::atomic<bool> g_warnFactory{false};
std::atomic<bool> g_warnNoOutputs{false};
std::atomic<bool> g_warnOutput6{false};
std::atomic<bool> g_warnDisplayConfig{false};

std::string Narrow(const wchar_t* w)
{
    if (!w || !*w) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    s.resize(static_cast<size_t>(n - 1));
    return s;
}

DisplayRect ToRect(const RECT& r) { return {r.left, r.top, r.right, r.bottom}; }

DisplayInfo::ColourSpace FromDxgi(DXGI_COLOR_SPACE_TYPE cs)
{
    switch (cs)
    {
        case DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709:   return DisplayInfo::ColourSpace::SrgbNonlinear;
        case DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020: return DisplayInfo::ColourSpace::Hdr10St2084;
        case DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709:   return DisplayInfo::ColourSpace::ScRgbLinear;
        default:                                        return DisplayInfo::ColourSpace::Other;
    }
}

// What DisplayConfig knows about the monitor behind one GDI source.
struct TargetInfo
{
    std::string gdiName;
    std::string monitorName;
    float sdrWhiteNits = 0.0f;
    std::optional<bool> advancedColourSupported;
    std::optional<bool> advancedColourEnabled;
    bool wideColourEnforced = false;   // advanced colour on an SDR display (not HDR)
};

template <typename T>
bool GetDeviceInfo(T& info, DISPLAYCONFIG_DEVICE_INFO_TYPE type, LUID adapter, UINT32 id)
{
    info.header.type = type;
    info.header.size = sizeof(T);
    info.header.adapterId = adapter;
    info.header.id = id;
    return DisplayConfigGetDeviceInfo(&info.header) == ERROR_SUCCESS;
}

std::vector<TargetInfo> QueryTargets()
{
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
    LONG result = ERROR_INSUFFICIENT_BUFFER;
    // The configuration can change between the size query and the query.
    for (int attempt = 0; attempt < 3 && result == ERROR_INSUFFICIENT_BUFFER; ++attempt)
    {
        UINT32 pathCount = 0;
        UINT32 modeCount = 0;
        result = GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount);
        if (result != ERROR_SUCCESS) break;
        paths.resize(pathCount);
        modes.resize(modeCount);
        result = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(),
                                    &modeCount, modes.data(), nullptr);
        paths.resize(pathCount);
    }
    if (result != ERROR_SUCCESS)
    {
        WarnOnce(g_warnDisplayConfig, fmt::format("QueryDisplayConfig failed ({})", result));
        return {};
    }

    std::vector<TargetInfo> targets;
    targets.reserve(paths.size());
    for (const DISPLAYCONFIG_PATH_INFO& path : paths)
    {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        if (!GetDeviceInfo(source, DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME,
                           path.sourceInfo.adapterId, path.sourceInfo.id))
            continue;
        TargetInfo t;
        t.gdiName = Narrow(source.viewGdiDeviceName);

        const LUID adapter = path.targetInfo.adapterId;
        const UINT32 id = path.targetInfo.id;
        DISPLAYCONFIG_TARGET_DEVICE_NAME target{};
        if (GetDeviceInfo(target, DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, adapter, id))
            t.monitorName = Narrow(target.monitorFriendlyDeviceName);
        // SDRWhiteLevel is in thousandths of 80 nits (DISPLAYCONFIG_SDR_WHITE_LEVEL).
        DISPLAYCONFIG_SDR_WHITE_LEVEL white{};
        if (GetDeviceInfo(white, DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL, adapter, id))
            t.sdrWhiteNits = static_cast<float>(white.SDRWhiteLevel) / 1000.0f * 80.0f;
        DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO colour{};
        if (GetDeviceInfo(colour, DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO, adapter, id))
        {
            t.advancedColourSupported = colour.advancedColorSupported != 0;
            t.advancedColourEnabled = colour.advancedColorEnabled != 0;
            t.wideColourEnforced = colour.wideColorEnforced != 0;
        }
        targets.push_back(std::move(t));
    }
    return targets;
}

void ApplyTarget(DisplayInfo& d, std::span<const TargetInfo> targets)
{
    const auto it = std::ranges::find(targets, d.deviceName, &TargetInfo::gdiName);
    if (it == targets.end()) return;
    if (!it->monitorName.empty()) d.name = it->monitorName;
    d.sdrWhiteNits = it->sdrWhiteNits;
    d.advancedColourSupported = it->advancedColourSupported;
    d.advancedColourEnabled = it->advancedColourEnabled;
    // Without DXGI 1.6 the colour space is unknown: advanced colour on a display that is
    // not merely enforcing wide colour (SDR) means HDR.
    if (d.colourSpace == DisplayInfo::ColourSpace::Unknown && it->advancedColourEnabled)
        d.hdrActive = *it->advancedColourEnabled && !it->wideColourEnforced;
}

DisplayInfo DescribeOutput(IDXGIOutput& output, const std::string& adapterName)
{
    DisplayInfo d;
    d.adapter = adapterName;
    DXGI_OUTPUT_DESC desc{};
    if (SUCCEEDED(output.GetDesc(&desc)))
    {
        d.deviceName = Narrow(desc.DeviceName);
        d.desktop = ToRect(desc.DesktopCoordinates);
    }
    ComPtr<IDXGIOutput6> output6;
    DXGI_OUTPUT_DESC1 desc1{};
    if (SUCCEEDED(output.QueryInterface(IID_PPV_ARGS(&output6))) && SUCCEEDED(output6->GetDesc1(&desc1)))
    {
        d.colourSpace = FromDxgi(desc1.ColorSpace);
        d.hdrActive = d.colourSpace == DisplayInfo::ColourSpace::Hdr10St2084;
        d.peakNits = desc1.MaxLuminance;
        d.fullFramePeakNits = desc1.MaxFullFrameLuminance;
        d.minNits = desc1.MinLuminance;
        d.bitsPerColour = static_cast<int>(desc1.BitsPerColor);
    }
    else
    {
        WarnOnce(g_warnOutput6, "IDXGIOutput6 not available (no HDR state or luminance)");
    }
    d.name = d.deviceName;
    return d;
}

} // namespace

std::vector<DisplayInfo> EnumerateDisplays()
{
    std::vector<DisplayInfo> displays;
    ComPtr<IDXGIFactory1> factory;
    if (const HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory)); FAILED(hr))
    {
        WarnOnce(g_warnFactory, fmt::format("CreateDXGIFactory1 failed (0x{:08x})", static_cast<uint32_t>(hr)));
        return displays;
    }
    for (UINT a = 0;; ++a)
    {
        ComPtr<IDXGIAdapter1> adapter;
        if (FAILED(factory->EnumAdapters1(a, &adapter))) break;   // DXGI_ERROR_NOT_FOUND ends the list
        DXGI_ADAPTER_DESC1 adapterDesc{};
        const std::string adapterName = SUCCEEDED(adapter->GetDesc1(&adapterDesc)) ? Narrow(adapterDesc.Description) : std::string();
        for (UINT o = 0;; ++o)
        {
            ComPtr<IDXGIOutput> output;
            if (FAILED(adapter->EnumOutputs(o, &output))) break;
            displays.push_back(DescribeOutput(*output.Get(), adapterName));
        }
    }
    if (displays.empty())
    {
        WarnOnce(g_warnNoOutputs, "DXGI reports no display outputs");
        return displays;
    }
    const std::vector<TargetInfo> targets = QueryTargets();
    for (DisplayInfo& d : displays)
        ApplyTarget(d, targets);
    return displays;
}

std::optional<DisplayInfo> DisplayForWindow(void* nativeWindowHandle)
{
    auto* const hwnd = static_cast<HWND>(nativeWindowHandle);
    if (!hwnd) return std::nullopt;
    const std::vector<DisplayInfo> displays = EnumerateDisplays();
    // The monitor Windows itself assigns the window to (also right for a minimised window).
    MONITORINFOEXW monitor{};
    monitor.cbSize = sizeof(monitor);
    if (HMONITOR hm = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST); hm && GetMonitorInfoW(hm, &monitor))
    {
        const std::string device = Narrow(monitor.szDevice);
        if (const auto it = std::ranges::find(displays, device, &DisplayInfo::deviceName); it != displays.end())
            return *it;
    }
    RECT r{};
    if (!GetWindowRect(hwnd, &r)) return std::nullopt;
    if (const DisplayInfo* d = DisplayForRect(displays, ToRect(r)))
        return *d;
    return std::nullopt;
}

#else

namespace {
std::atomic<bool> g_warnUnsupported{false};
} // namespace

std::vector<DisplayInfo> EnumerateDisplays()
{
    WarnOnce(g_warnUnsupported, "not implemented on this platform");
    return {};
}

std::optional<DisplayInfo> DisplayForWindow(void* /*nativeWindowHandle*/)
{
    WarnOnce(g_warnUnsupported, "not implemented on this platform");
    return std::nullopt;
}

#endif

} // namespace bhr
