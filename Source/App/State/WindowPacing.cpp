// App/State/WindowPacing.cpp - the window's saved start state and the frame limit choices.

#include "App/State/WindowPacing.h"
#include "App/UserSettings.h"

#include <fmt/format.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

namespace bhr {

namespace {

constexpr int kMinWindowW = 320;
constexpr int kMinWindowH = 200;

} // namespace

double FramePeriod(WindowPacing& pacing, bool uncapped, double farSkyMs)
{
    const double base = uncapped || pacing.fpsCap <= 0 ? 0.0 : 1.0 / pacing.fpsCap;
    if (base == 0.0 || !pacing.paceFarSky || !std::isfinite(farSkyMs) || farSkyMs <= 0.0)
    {
        pacing.skyMs = 0.0;
        return base;
    }

    // Aim for half the period in the sky pass. Smooth timing jitter over
    // several frames and never add a wait beyond a 30 fps period.
    constexpr double maxPeriod = 1.0 / 30.0;
    const double sample = std::min(farSkyMs, 1000.0 * maxPeriod);
    pacing.skyMs = pacing.skyMs > 0.0 ? std::lerp(pacing.skyMs, sample, 0.125) : sample;
    return std::max(base, std::min(maxPeriod, 2.0 * pacing.skyMs / 1000.0));
}

SavedWindow ReadSavedWindow(const std::string& settingsPath)
{
    SavedWindow w;
    const std::vector<settings::Row> rows = {
        {"window", "fullscreen", &w.fullscreen},
        {"window", "width", &w.width, 0, 16384},
        {"window", "height", &w.height, 0, 16384},
    };
    settings::Read(settings::LoadFile(settingsPath), rows);
    return w;
}

WindowStart DecideWindowStart(const SavedWindow& saved, bool windowedEnv, bool sizeGiven)
{
    WindowStart s;
    s.fullscreen = saved.fullscreen && !windowedEnv;
    if (!sizeGiven && saved.width >= kMinWindowW && saved.height >= kMinWindowH)
        s.size = WindowSize{saved.width, saved.height};
    return s;
}

std::size_t FrameLimitIndex(int cap)
{
    const auto it = std::find(kFrameLimits.begin(), kFrameLimits.end(), cap);
    return static_cast<std::size_t>(it - kFrameLimits.begin());   // kFrameLimits.size(): custom
}

std::string FrameLimitLabel(std::size_t index, int cap)
{
    if (index >= kFrameLimits.size())
        return fmt::format("Custom ({} fps)", cap);
    if (kFrameLimits[index] == 0)
        return "Off (vsync only)";
    return fmt::format("{} fps", kFrameLimits[index]);
}

} // namespace bhr
