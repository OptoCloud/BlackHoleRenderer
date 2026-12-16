// The JSON helpers declared in App/ScenarioIO.h (AppCore, so the tests link them).
#include "App/ScenarioIO.h"

#include "Utils/Log.h"

#include <nlohmann/json.hpp>

#include <set>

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

void WarnLegacyStarfield(const nlohmann::json& params, const std::string& source)
{
    const auto it = params.find("skyStarfield");
    if (it == params.end() || !it->is_boolean() || it->get<bool>())
        return;
    thread_local std::set<std::string> warned;
    if (warned.insert(source).second)
        LOG_WARN("{}: skyStarfield=false (a v1.0.0 file) is ignored, the generated sky is always the "
                 "starfield, so the sky differs from when it was saved", source);
}

} // namespace bhr
