#pragma once

// App/Presets.h - the built-in scenarios (App/ScenarioIO.cpp): their names and notes for the
// menus. Application::ApplyPreset puts one in place.

namespace bhr {

[[nodiscard]] int         PresetCount();
[[nodiscard]] const char* PresetName(int i);   // i clamped to the list
[[nodiscard]] const char* PresetNote(int i);

} // namespace bhr
