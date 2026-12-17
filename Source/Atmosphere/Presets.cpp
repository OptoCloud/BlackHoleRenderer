#include "Atmosphere/Presets.h"

#include <array>
#include <cmath>
#include <utility>

namespace bhr::atmo {

// The hygroscopic exponent gamma of (1 - RH)^-gamma is derived from kappa-Koehler growth at
// RH 0.8: scattering follows the particle cross-section, (1 + 4 kappa)^(2/3), so gamma =
// ln of that over ln 5. kappa: continental clean 0.4, average 0.3, polluted 0.2, urban 0.15,
// marine mixture 0.9, dust 0.03, smoke 0.1 (ACP 2007, 7, 1961). Stratospheric, Martian, Titan
// and cloud aerosols do not see the surface humidity: 0.
const AerosolKindData& AerosolKindInfo(AerosolKind k)
{
    // ssa and g at 440 / 550 / 680 nm. OPAC (Hess 1998, Table 3, RH 80 %) at 550 nm; spectral
    // trends from AERONET (Dubovik 2002): dust absorbs blue, smoke and urban absorb more in
    // the red; Mars dust ssa from Schneegans et al. 2024 (0.69 / 0.83 / 0.96); Titan haze,
    // Mars dust asymmetry and the per-band g are estimates (see docs/Atmosphere.md).
    static const std::array<AerosolKindData, kAerosolKindCount> table = {{
        {"none", {1.0, 1.0, 1.0}, {0.0, 0.0, 0.0}, 0.0, 0.0, 8.0},
        {"continental clean", {0.96, 0.972, 0.975}, {0.72, 0.709, 0.69}, 1.42, 0.395, 8.0},
        {"continental average", {0.93, 0.925, 0.92}, {0.715, 0.703, 0.685}, 1.42, 0.327, 8.0},
        {"continental polluted", {0.90, 0.892, 0.885}, {0.71, 0.698, 0.68}, 1.45, 0.243, 8.0},
        {"urban", {0.84, 0.817, 0.79}, {0.70, 0.689, 0.67}, 1.43, 0.196, 2.0},
        {"maritime", {0.997, 0.997, 0.997}, {0.78, 0.772, 0.76}, 0.08, 0.63, 1.0},
        {"desert dust", {0.86, 0.888, 0.92}, {0.74, 0.729, 0.72}, 0.17, 0.047, 2.0},
        {"smoke", {0.92, 0.90, 0.87}, {0.66, 0.65, 0.63}, 1.8, 0.14, 2.0},
        {"volcanic sulfate", {1.0, 1.0, 1.0}, {0.72, 0.70, 0.68}, 1.14, 0.0, 6.0},
        {"mars dust", {0.69, 0.83, 0.96}, {0.72, 0.68, 0.64}, 0.0, 0.0, 11.0},
        {"tholin haze", {0.80, 0.90, 0.95}, {0.70, 0.70, 0.70}, 1.43, 0.0, 40.0},
        {"water droplets", {1.0, 1.0, 1.0}, {0.85, 0.85, 0.85}, 0.0, 0.0, 1.0},
        {"custom", {1.0, 1.0, 1.0}, {0.7, 0.7, 0.7}, 1.0, 0.0, 8.0},
    }};
    return table[static_cast<size_t>(k)];
}

std::string_view PresetName(Preset p)
{
    switch (p)
    {
    case Preset::EarthClear: return "Earth, clear";
    case Preset::EarthSummerHaze: return "Earth, summer haze";
    case Preset::EarthAfterEruption: return "Earth, after an eruption";
    case Preset::EarthWildfireSmoke: return "Earth, wildfire smoke";
    case Preset::Mars: return "Mars";
    case Preset::Titan: return "Titan";
    case Preset::VenusAboveClouds: return "Venus, above the clouds";
    case Preset::IceGiant: return "Ice giant";
    case Preset::ThinColdCo2: return "Thin cold CO2";
    }
    return "?";
}

namespace {

// The US Standard Atmosphere 1976 layers (geopotential km, temperature K) as geometric
// layers: z = R0 H / (R0 - H), R0 = 6356.766 km, lapse from the base temperatures.
void SetStandardEarthLayers(AtmosphereDesc& d)
{
    static constexpr std::array<std::pair<double, double>, 7> geo = {{
        {0, 288.15}, {11, 216.65}, {20, 216.65}, {32, 228.65}, {47, 270.65}, {51, 270.65}, {71, 214.65}}};
    constexpr double r0 = 6356.766;
    std::array<double, 7> z{};
    for (size_t i = 0; i < z.size(); ++i) z[i] = r0 * geo[i].first / (r0 - geo[i].first);
    for (size_t i = 0; i < z.size(); ++i)
    {
        const double next = i + 1 < z.size() ? (geo[i + 1].second - geo[i].second) / (z[i + 1] - z[i]) : 0.0;
        d.temperature[i] = {z[i], next};
    }
    d.temperatureLayers = 7;
}

AtmosphereDesc Earth()
{
    AtmosphereDesc d;
    d.radiusKm = 6371.0;
    d.surfaceGravity = 9.80665;
    d.groundAlbedoRgb = {0.30, 0.28, 0.22};
    d.surfacePressurePa = 101325.0;
    d.surfaceTempK = 288.15;
    SetStandardEarthLayers(d);
    d.gas = {0.78084, 0.20946, 0.00042, 0.00934, 0.0, 0.0, 0.0};
    d.relativeHumidity = 0.4;
    d.ozone = {300.0, 22.0, 6.5};
    d.aerosol[0] = {AerosolKind::ContinentalClean, 0.05};
    d.aerosol[0].angstrom = 1.3;
    d.topKm = 100.0;
    return d;
}

} // namespace

AtmosphereDesc MakePreset(Preset p)
{
    AtmosphereDesc d = Earth();
    switch (p)
    {
    case Preset::EarthClear:
        break;
    case Preset::EarthSummerHaze:
        d.relativeHumidity = 0.8;
        d.aerosol[0] = {AerosolKind::ContinentalAverage, 0.2};
        d.no2 = {0.2, 0.0, 1.5};
        break;
    case Preset::EarthAfterEruption:
        d.aerosol[1] = {AerosolKind::VolcanicSulfate, 0.15, 0.0, 18.0, 25.0};
        break;
    case Preset::EarthWildfireSmoke:
        d.aerosol[1] = {AerosolKind::Smoke, 1.5, 0.0, 1.0, 4.0};
        d.no2 = {0.5, 0.0, 1.5};
        break;
    case Preset::Mars:
        d = {};
        d.radiusKm = 3389.5;
        d.surfaceGravity = 3.73;
        d.groundAlbedoRgb = {0.40, 0.25, 0.10};
        d.surfacePressurePa = 636.0;
        d.surfaceTempK = 214.0;
        d.temperature[0] = {0.0, -1.8};
        d.temperature[1] = {40.0, 0.0};
        d.temperatureLayers = 2;
        d.gas = {0.0259, 0.0, 0.951, 0.0194, 0.0, 0.0, 0.0};
        d.aerosol[0] = {AerosolKind::MarsDust, 0.5};
        d.topKm = 120.0;
        break;
    case Preset::Titan:
        d = {};
        d.radiusKm = 2574.8;
        d.surfaceGravity = 1.352;
        d.groundAlbedoRgb = {0.15, 0.10, 0.05};
        d.surfacePressurePa = 146700.0;
        d.surfaceTempK = 94.0;
        d.temperature[0] = {0.0, -0.56};
        d.temperature[1] = {42.0, 0.43};
        d.temperatureLayers = 2;
        d.gas = {0.942, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0565};
        d.aerosol[0] = {AerosolKind::TholinHaze, 3.0};
        d.extraDepthRgb = {0.25, 0.05, 0.0};
        d.extraScaleHeightKm = 20.0;
        d.topKm = 300.0;
        break;
    case Preset::VenusAboveClouds:
        d = {};
        d.radiusKm = 6051.8 + 70.0;   // the reference level is the cloud top
        d.surfaceGravity = 8.67;
        d.groundAlbedoRgb = {0.85, 0.85, 0.70};
        d.surfacePressurePa = 4000.0;
        d.surfaceTempK = 240.0;
        d.temperature[0] = {0.0, -0.5};
        d.temperatureLayers = 1;
        d.gas = {0.035, 0.0, 0.965, 0.0, 0.0, 0.0, 0.0};
        d.aerosol[0] = {AerosolKind::Custom, 0.5, 4.0};
        d.aerosol[0].overrideOptics = true;
        d.aerosol[0].ssa = {0.99, 0.995, 0.999};
        d.aerosol[0].g = {0.75, 0.72, 0.70};
        d.extraDepthRgb = {0.0, 0.03, 0.15};   // the unknown blue absorber
        d.extraScaleHeightKm = 6.0;
        d.topKm = 60.0;
        break;
    case Preset::IceGiant:
        d = {};
        d.radiusKm = 25362.0;
        d.surfaceGravity = 8.69;
        d.groundAlbedoRgb = {0.0, 0.0, 0.0};
        d.surfacePressurePa = 100000.0;
        d.surfaceTempK = 76.0;
        d.temperature[0] = {0.0, -0.36};
        d.temperature[1] = {63.0, 0.0};
        d.temperatureLayers = 2;
        d.gas = {0.0, 0.0, 0.0, 0.0, 0.83, 0.15, 0.02};
        d.aerosol[0] = {AerosolKind::TholinHaze, 0.05, 50.0};
        d.extraDepthRgb = {0.5, 0.05, 0.0};
        d.extraScaleHeightKm = 27.0;
        d.topKm = 330.0;
        break;
    case Preset::ThinColdCo2:
        d = {};
        d.radiusKm = 3389.5;
        d.surfaceGravity = 3.73;
        d.groundAlbedoRgb = {0.30, 0.25, 0.20};
        d.surfacePressurePa = 60.0;
        d.surfaceTempK = 170.0;
        d.gas = {0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0};
        d.topKm = 120.0;
        break;
    }
    return d;
}

} // namespace bhr::atmo
