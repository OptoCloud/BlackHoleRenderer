// The JSON helpers declared in App/ScenarioIO.h (AppCore, so the tests link them).
#include "App/ScenarioIO.h"

#include <nlohmann/json.hpp>

namespace bhr {

nlohmann::json PostToJson(bool on, const post::PostProcessSettings& ps)
{
    nlohmann::json j = post::PostSettingsToJson(ps);
    j["on"] = on;
    return j;
}

void PostFromJson(const nlohmann::json& j, bool& on, post::PostProcessSettings& ps)
{
    if (!j.is_object()) return;
    if (auto it = j.find("on"); it != j.end() && it->is_boolean()) on = it->get<bool>();
    post::PostSettingsFromJson(j, ps);
}

} // namespace bhr
