// JSON pieces shared by the user settings file (SettingsIO.cpp) and scenario files
// (ScenarioIO.cpp).
#pragma once

#include "PostProcessCore/PostSettingsJson.h"

#include <nlohmann/json.hpp>

namespace bhr {

// Realtime post FX settings <-> JSON. One writer and one reader, used by the user settings
// file and by scenarios (key names are part of both file formats: do not rename).
// The whole grade (post::PostSettingsToJson) plus the "on" switch of the realtime post.
// Older files hold the legacy realtime-only post keys; PostSettingsFromJson reads those.
inline nlohmann::json PostToJson(bool on, const post::PostProcessSettings& ps)
{
    nlohmann::json j = post::PostSettingsToJson(ps);
    j["on"] = on;
    return j;
}

// Missing or wrongly typed keys keep their current value.
inline void PostFromJson(const nlohmann::json& j, bool& on, post::PostProcessSettings& ps)
{
    if (!j.is_object()) return;
    if (auto it = j.find("on"); it != j.end() && it->is_boolean()) on = it->get<bool>();
    post::PostSettingsFromJson(j, ps);
}

} // namespace bhr
