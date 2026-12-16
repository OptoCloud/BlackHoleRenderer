#include "App/State/DisplaySettings.h"

#include "Utils/Env.h"

#include <algorithm>
#include <cctype>
#include <format>
#include <string>

namespace bhr {

std::string_view ToString(DitherMode m)
{
    switch (m)
    {
    case DitherMode::On:  return "on";
    case DitherMode::Off: return "off";
    default:              return "auto";
    }
}

std::optional<DitherMode> ParseDitherMode(std::string_view s)
{
    std::string low(s);
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (low == "auto") return DitherMode::Auto;
    if (low == "on")   return DitherMode::On;
    if (low == "off")  return DitherMode::Off;
    return std::nullopt;
}

float EffectiveDither(float strength, DitherMode mode, bool eightBitOutput)
{
    switch (mode)
    {
    case DitherMode::Off: return 0.0f;
    case DitherMode::On:  return strength;
    default:              return eightBitOutput ? strength : 0.0f;
    }
}

float PaperWhiteNits(const DisplaySettings& s, const DisplayInfo* display)
{
    if (s.paperWhiteNits > 0.0f)
        return s.paperWhiteNits;
    if (display && display->sdrWhiteNits > 0.0f)
        return display->sdrWhiteNits;
    return 80.0f;
}

float PeakNits(const DisplaySettings& s, const DisplayInfo* display)
{
    if (s.peakNits > 0.0f)
        return s.peakNits;
    if (display && display->peakNits > 0.0f)
        return display->peakNits;
    return 0.0f;
}

DisplayEnv ReadDisplayEnv()
{
    DisplayEnv env;
    if (const char* m = EnvString("BHR_HDR"))
        env.mode = ParseOutputModeSetting(m);
    if (double v = 0.0; EnvNumber("BHR_PAPER_WHITE", v, 1.0, kPaperWhiteMax))
        env.paperWhiteNits = static_cast<float>(v);
    if (double v = 0.0; EnvNumber("BHR_PEAK_NITS", v, 1.0, kPeakNitsMax))
        env.peakNits = static_cast<float>(v);
    return env;
}

DisplaySettings ApplyDisplayEnv(DisplaySettings s, const DisplayEnv& env)
{
    if (env.mode)
        s.mode = *env.mode;
    if (env.paperWhiteNits)
        s.paperWhiteNits = *env.paperWhiteNits;
    if (env.peakNits)
        s.peakNits = *env.peakNits;
    return s;
}

std::string OutputStatusLine(OutputMode mode, float paperWhiteNits)
{
    switch (mode)
    {
    case OutputMode::Sdr8:    return "SDR 8-bit sRGB";
    case OutputMode::Sdr10:   return "SDR 10-bit sRGB";
    case OutputMode::Sdr16:   return "SDR fp16 sRGB";
    case OutputMode::ScRgb16: return std::format("HDR scRGB fp16, paper white {:.0f} nits", paperWhiteNits);
    case OutputMode::Hdr10:   return std::format("HDR10 PQ 10-bit, paper white {:.0f} nits", paperWhiteNits);
    }
    return "?";
}

} // namespace bhr
