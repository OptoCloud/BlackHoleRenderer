#pragma once
// Atmosphere/Presets.h - filled AtmosphereDesc for the supported atmospheres.

#include "Atmosphere/AtmosphereDesc.h"

#include <string_view>

namespace bhr::atmo {

enum class Preset
{
    EarthClear, EarthSummerHaze, EarthAfterEruption, EarthWildfireSmoke,
    Mars, Titan, VenusAboveClouds, IceGiant, ThinColdCo2,
};
constexpr int kPresetCount = 9;   // Airless is an AtmosphereDesc with no gas: not a preset here

std::string_view PresetName(Preset p);
AtmosphereDesc MakePreset(Preset p);

} // namespace bhr::atmo
