#include "PostProcessCore/PostSettingsJson.h"

#include "PostProcessCore/PostEffects.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>

namespace bhr::post {

using json = nlohmann::json;

namespace {

// One table drives both directions, so a field cannot be written and forgotten on read.
template<class Fn>
void VisitScalars(PostProcessSettings& s, Fn&& fn)
{
    fn("exposureEV", s.exposureEV);
    fn("gamma", s.gamma);
    fn("bloomEnable", s.bloomEnable);
    fn("bloomThreshold", s.bloomThreshold);
    fn("bloomKnee", s.bloomKnee);
    fn("bloomIntensity", s.bloomIntensity);
    fn("bloomScatter", s.bloomScatter);
    fn("bloomHaloRadius", s.bloomHaloRadius);
    fn("flareEnable", s.flareEnable);
    fn("flareIntensity", s.flareIntensity);
    fn("apertureBlades", s.apertureBlades);
    fn("apertureRotation", s.apertureRotation);
    fn("apertureRoundness", s.apertureRoundness);
    fn("apertureCurvature", s.apertureCurvature);
    fn("diffractionEnable", s.diffractionEnable);
    fn("diffractionScale", s.diffractionScale);
    fn("diffractionStrength", s.diffractionStrength);
    fn("diffractionSoftness", s.diffractionSoftness);
    fn("lensDustEnable", s.lensDustEnable);
    fn("lensDust", s.lensDust);
    fn("lensSmudgeEnable", s.lensSmudgeEnable);
    fn("lensSmudge", s.lensSmudge);
    fn("lensDirtSeed", s.lensDirtSeed);
    fn("ghostsEnable", s.ghostsEnable);
    fn("ghostStrength", s.ghostStrength);
    fn("ghostDispersion", s.ghostDispersion);
    fn("anamorphicStreak", s.anamorphicStreak);
    fn("streakLength", s.streakLength);
    fn("autoSourcesEnable", s.autoSourcesEnable);
    fn("sourceThreshold", s.sourceThreshold);
    fn("maxAutoSources", s.maxAutoSources);
    fn("grainEnable", s.grainEnable);
    fn("grainStrength", s.grainStrength);
    fn("grainClump", s.grainClump);
    fn("grainChroma", s.grainChroma);
    fn("grainSeed", s.grainSeed);
    fn("lateralCA", s.lateralCA);
    fn("vignette", s.vignette);
    fn("vignetteFovYDeg", s.vignetteFovYDeg);
    fn("sensorNoiseEnable", s.sensorNoiseEnable);
    fn("sensorGain", s.sensorGain);
    fn("sensorReadNoise", s.sensorReadNoise);
    fn("tidalAxisEnable", s.tidalAxisEnable);
    fn("tidalAxisAngle", s.tidalAxisAngle);
    fn("stressSeed", s.stressSeed);
    fn("crackShear", s.crackShear);
    fn("rsReadout", s.rsReadout);
    // Effect system. The camera-failure strengths themselves (stressRadiation, ...) are
    // per-frame results of the drivers and are no longer stored; old files' keys are ignored.
    fn("anamorphicEnable", s.anamorphicEnable);
    fn("lateralCAEnable", s.lateralCAEnable);
    fn("vignetteEnable", s.vignetteEnable);
    fn("tidalOpticsEnable", s.tidalOpticsEnable);
    fn("tidalOpticsMax", s.tidalOpticsMax);
    fn("radiationEnable", s.radiationEnable);
    fn("radiationMax", s.radiationMax);
    fn("thermalEnable", s.thermalEnable);
    fn("thermalMax", s.thermalMax);
    fn("linkEnable", s.linkEnable);
    fn("linkMax", s.linkMax);
    fn("doseEnable", s.doseEnable);
    fn("doseMax", s.doseMax);
    fn("crackEnable", s.crackEnable);
    // VHS; vhsFormat / vhsSpeed / vhsDisplay are enums below.
    fn("vhsEnable", s.vhsEnable);
    fn("vhsWear", s.vhsWear);
    fn("vhsGenerations", s.vhsGenerations);
    fn("vhsTracking", s.vhsTracking);
    fn("vhsTension", s.vhsTension);
    fn("vhsJitter", s.vhsJitter);
    fn("vhsHeadSwitch", s.vhsHeadSwitch);
    fn("vhsSharpness", s.vhsSharpness);
    fn("vhsHeadClog", s.vhsHeadClog);
    fn("vhsNoise", s.vhsNoise);
    fn("vhsSeed", s.vhsSeed);
    fn("driverFluxLo", s.driverMapping.fluxLo);
    fn("driverFluxHi", s.driverMapping.fluxHi);
    fn("driverTidalLo", s.driverMapping.tidalLo);
    fn("driverTidalHi", s.driverMapping.tidalHi);
    fn("driverTempLo", s.driverMapping.tempLo);
    fn("driverTempHi", s.driverMapping.tempHi);
    fn("driverGloadLo", s.driverMapping.gloadLo);
    fn("driverGloadHi", s.driverMapping.gloadHi);
}

template<class E>
void ReadEnum(const json& j, const char* key, E& v, uint32_t maxValue)
{
    if (auto it = j.find(key); it != j.end() && it->is_number_integer())
        v = static_cast<E>(std::clamp<int64_t>(it->get<int64_t>(), 0, maxValue));
}

constexpr std::array<const char*, 3> kCombineNames = {"sum", "max", "product"};

json DriverJson(uint8_t id) { return PostDriverName(id); }

void ReadDriver(const json& o, const char* key, uint8_t& id)
{
    if (auto it = o.find(key); it != o.end() && it->is_string())
    {
        uint8_t v;
        if (PostDriverFromName(it->get<std::string>(), v)) id = v;
    }
}

template<class T>
void ReadNum(const json& o, const char* key, T& v)
{
    if (auto it = o.find(key); it != o.end() && it->is_number()) v = it->get<T>();
}

// "fxResponse": {"<effect>": {"combine": "sum", "terms": [{"driver", "weight", "threshold", "exponent"}]}}
json ResponsesToJson(const PostProcessSettings& s)
{
    json fx = json::object();
    for (int e = 0; e < kPostEffectCount; ++e)
    {
        const PostResponse& r = s.fxResponse[e];
        json terms = json::array();
        for (int i = 0; i < std::min<int>(r.count, kPostMaxTerms); ++i)
            terms.push_back({{"driver", DriverJson(r.term[i].driver)}, {"weight", r.term[i].weight},
                             {"threshold", r.term[i].threshold}, {"exponent", r.term[i].exponent}});
        fx[PostEffectInfoOf(static_cast<PostEffect>(e)).key] =
            {{"combine", kCombineNames[std::min<int>(static_cast<int>(r.combine), 2)]}, {"terms", std::move(terms)}};
    }
    return fx;
}

void ResponsesFromJson(const json& fx, PostProcessSettings& s)
{
    if (!fx.is_object()) return;
    for (auto it = fx.begin(); it != fx.end(); ++it)
    {
        PostEffect e;
        if (!PostEffectFromName(it.key(), e) || !it->is_object()) continue;
        PostResponse r;
        if (auto c = it->find("combine"); c != it->end() && c->is_string())
            for (int k = 0; k < 3; ++k)
                if (*c == kCombineNames[k]) r.combine = static_cast<PostCombine>(k);
        if (auto t = it->find("terms"); t != it->end() && t->is_array())
        {
            r.count = 0;
            for (const json& o : *t)
            {
                if (!o.is_object() || r.count >= kPostMaxTerms) continue;
                PostResponseTerm& term = r.term[r.count++];
                ReadDriver(o, "driver", term.driver);
                ReadNum(o, "weight", term.weight);
                ReadNum(o, "threshold", term.threshold);
                ReadNum(o, "exponent", term.exponent);
                term.exponent = std::clamp(term.exponent, 0.01f, 16.0f);
            }
        }
        s.fxResponse[static_cast<int>(e)] = r;
    }
}

// "events": {"lensFracture": {"enable", "trigger": "driver"|"time", "time", "driver", "threshold",
// "severity", "initial"}}
json EventsToJson(const PostProcessSettings& s)
{
    json ev = json::object();
    for (int k = 0; k < kPostEventCount; ++k)
    {
        const PostEvent& e = s.events[k];
        ev[PostEventKey(static_cast<PostEventKind>(k))] = {
            {"enable", e.enable}, {"trigger", e.trigger == PostTrigger::Time ? "time" : "driver"},
            {"time", e.time}, {"driver", DriverJson(e.driver)}, {"threshold", e.threshold},
            {"severity", DriverJson(e.severity)}, {"initial", e.initial}};
    }
    return ev;
}

void EventsFromJson(const json& ev, PostProcessSettings& s)
{
    if (!ev.is_object()) return;
    for (int k = 0; k < kPostEventCount; ++k)
    {
        auto it = ev.find(PostEventKey(static_cast<PostEventKind>(k)));
        if (it == ev.end() || !it->is_object()) continue;
        PostEvent& e = s.events[k];
        if (auto b = it->find("enable"); b != it->end() && b->is_boolean()) e.enable = b->get<bool>();
        if (auto t = it->find("trigger"); t != it->end() && t->is_string())
            e.trigger = *t == "time" ? PostTrigger::Time : PostTrigger::Driver;
        ReadNum(*it, "time", e.time);
        ReadDriver(*it, "driver", e.driver);
        ReadNum(*it, "threshold", e.threshold);
        ReadDriver(*it, "severity", e.severity);
        ReadNum(*it, "initial", e.initial);
        e.initial = std::clamp(e.initial, 0, 4);
    }
}

} // namespace

json PostSettingsToJson(const PostProcessSettings& in)
{
    PostProcessSettings s = in;
    json j = json::object();
    VisitScalars(s, [&](const char* k, auto& v) { j[k] = v; });
    j["tonemap"]     = static_cast<int>(s.tonemap);
    j["bloomMode"]   = static_cast<int>(s.bloomMode);
    j["ghostSource"] = static_cast<int>(s.ghostSource);
    j["glitchStyle"] = static_cast<int>(s.glitchStyle);
    j["crackSite"]   = static_cast<int>(s.crackSite);
    j["vhsFormat"]   = static_cast<int>(s.vhsFormat);
    j["vhsSpeed"]    = static_cast<int>(s.vhsSpeed);
    j["vhsDisplay"]  = static_cast<int>(s.vhsDisplay);
    json lights = json::array();
    for (int i = 0; i < std::clamp(s.flareLightCount, 0, kMaxFlareLights); ++i)
        lights.push_back({{"uv", {s.flareLightUV[i].x, s.flareLightUV[i].y}},
                          {"color", {s.flareLightColor[i].x, s.flareLightColor[i].y, s.flareLightColor[i].z}}});
    j["flareLights"] = lights;
    j["fxResponse"]  = ResponsesToJson(s);
    j["events"]      = EventsToJson(s);
    return j;
}

void PostSettingsFromJson(const json& j, PostProcessSettings& s)
{
    if (!j.is_object()) return;
    VisitScalars(s, [&](const char* k, auto& v) {
        using T = std::remove_reference_t<decltype(v)>;
        const auto it = j.find(k);
        if (it == j.end()) return;
        if constexpr (std::is_same_v<T, bool>) { if (it->is_boolean()) v = it->get<bool>(); }
        else if constexpr (std::is_same_v<T, uint32_t>) { if (it->is_number_unsigned()) v = it->get<uint32_t>(); }
        else { if (it->is_number()) v = it->get<T>(); }
    });
    ReadEnum(j, "tonemap", s.tonemap, 3);
    ReadEnum(j, "bloomMode", s.bloomMode, 1);
    ReadEnum(j, "ghostSource", s.ghostSource, 1);
    ReadEnum(j, "glitchStyle", s.glitchStyle, 2);
    ReadEnum(j, "crackSite", s.crackSite, 1);
    ReadEnum(j, "vhsFormat", s.vhsFormat, 1);
    ReadEnum(j, "vhsSpeed", s.vhsSpeed, 2);
    ReadEnum(j, "vhsDisplay", s.vhsDisplay, 1);
    s.vhsGenerations = std::clamp(s.vhsGenerations, 1, 5);

    // Legacy realtime keys (VRPostFX::Settings).
    auto oldBool = [&](const char* k, bool& v) { if (auto it = j.find(k); it != j.end() && it->is_boolean()) v = it->get<bool>(); };
    oldBool("bloom", s.bloomEnable);
    oldBool("grain", s.grainEnable);
    if (j.contains("bloom") && !j.contains("bloomMode"))
        s.bloomMode = PostProcessSettings::BloomMode::Pyramid;

    if (auto it = j.find("flareLights"); it != j.end() && it->is_array())
    {
        s.flareLightCount = 0;
        for (const json& l : *it)
        {
            if (s.flareLightCount >= kMaxFlareLights) break;
            if (!l.is_object()) continue;
            const auto uv = l.find("uv"), col = l.find("color");
            if (uv == l.end() || col == l.end() || !uv->is_array() || !col->is_array() || uv->size() != 2 || col->size() != 3)
                continue;
            auto numbers = [](const json& a) { for (const json& e : a) if (!e.is_number()) return false; return true; };
            if (!numbers(*uv) || !numbers(*col))
                continue;               // a hand-edited entry with a string or null in it
            const int i = s.flareLightCount++;
            s.flareLightUV[i]    = Vec2((*uv)[0].get<float>(), (*uv)[1].get<float>());
            s.flareLightColor[i] = Vec3((*col)[0].get<float>(), (*col)[1].get<float>(), (*col)[2].get<float>());
        }
    }

    if (auto it = j.find("fxResponse"); it != j.end()) ResponsesFromJson(*it, s);
    if (auto it = j.find("events"); it != j.end()) EventsFromJson(*it, s);

    // Ranges where a stored value would break the grade.
    s.apertureBlades  = std::clamp(s.apertureBlades, 0, 16);
    s.maxAutoSources  = std::clamp(s.maxAutoSources, 0, kMaxFlareEmitters);
    s.grainClump      = std::max(s.grainClump, 0.05f);
    s.crackShear      = std::clamp(s.crackShear, 0.0f, 10.0f);
    s.vignetteFovYDeg = std::clamp(s.vignetteFovYDeg, 1.0f, 170.0f);
}

} // namespace bhr::post
