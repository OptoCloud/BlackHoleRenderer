// JSON pieces shared by the user settings file (SettingsIO.cpp) and scenario files
// (ScenarioIO.cpp).
#pragma once

#include "PostProcessCore/PostSettingsJson.h"

#include <nlohmann/json_fwd.hpp>

#include <string>

namespace bhr {

// Realtime post FX settings <-> JSON. One writer and one reader, used by the user settings
// file and by scenarios (key names are part of both file formats: do not rename).
// The whole grade (post::PostSettingsToJson) plus the "on" switch of the realtime post.
// Older files hold the legacy realtime-only post keys; PostSettingsFromJson reads those.
nlohmann::json PostToJson(bool on, const post::PostProcessSettings& ps);

// Missing or wrongly typed keys keep their current value.
void PostFromJson(const nlohmann::json& j, bool& on, post::PostProcessSettings& ps);

// A parameter block saved by v1.0.0 with skyStarfield=false loads with a different sky (the
// switch is gone, the generated sky is always the starfield): logs one warning per `source`
// and process. Does nothing otherwise.
void WarnLegacyStarfield(const nlohmann::json& params, const std::string& source);

} // namespace bhr
