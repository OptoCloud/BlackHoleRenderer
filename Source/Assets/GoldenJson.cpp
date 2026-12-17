// Tolerance file (de)serialisation for Assets/GoldenCompare.h. Kept out of the header so
// json.hpp stays in a .cpp.

#include "Assets/GoldenCompare.h"

#include <nlohmann/json.hpp>

namespace bhr::golden {

namespace {

using nlohmann::json;

json MetricsToJson(const Metrics& m)
{
    return {{"l1", m.l1}, {"l2", m.l2}, {"p999", m.p999}, {"maxErr", m.maxErr},
            {"grossFrac", m.grossFrac}, {"tileMean", m.tileMean}, {"tileGross", m.tileGross}};
}

Metrics MetricsFromJson(const json& j)
{
    Metrics m;
    m.l1 = j.at("l1").get<double>();
    m.l2 = j.at("l2").get<double>();
    m.p999 = j.at("p999").get<double>();
    m.maxErr = j.at("maxErr").get<double>();
    m.grossFrac = j.at("grossFrac").get<double>();
    m.tileMean = j.at("tileMean").get<double>();
    m.tileGross = j.at("tileGross").get<double>();
    return m;
}

const char* KindName(ChannelKind k)
{
    switch (k)
    {
    case ChannelKind::Hdr:   return "hdr";
    case ChannelKind::Float: return "float";
    case ChannelKind::Count: return "count";
    case ChannelKind::Statistic: return "statistic";
    }
    return "hdr";
}

ChannelKind KindFromName(const std::string& s)
{
    if (s == "float") return ChannelKind::Float;
    if (s == "count") return ChannelKind::Count;
    if (s == "statistic") return ChannelKind::Statistic;
    return ChannelKind::Hdr;
}

} // namespace

std::string ToleranceToJson(const ToleranceSet& t)
{
    json j;
    j["version"] = 1;
    j["margin"] = t.margin;
    j["runs"] = t.runs;
    j["width"] = t.width;
    j["height"] = t.height;
    j["device"] = t.device;
    json chans = json::array();
    for (const ChannelTolerance& c : t.channels)
        chans.push_back({{"name", c.name}, {"kind", KindName(c.kind)},
                         {"limit", MetricsToJson(c.limit)}, {"observedWorst", MetricsToJson(c.observedWorst)}});
    j["channels"] = std::move(chans);
    return j.dump(2) + "\n";
}

bool ToleranceFromJson(std::string_view text, ToleranceSet& out, std::string* error)
{
    try
    {
        const json j = json::parse(text);
        ToleranceSet t;
        t.margin = j.at("margin").get<double>();
        t.runs = j.at("runs").get<int>();
        t.width = j.at("width").get<int>();
        t.height = j.at("height").get<int>();
        t.device = j.value("device", std::string());
        for (const json& c : j.at("channels"))
        {
            ChannelTolerance ct;
            ct.name = c.at("name").get<std::string>();
            ct.kind = KindFromName(c.at("kind").get<std::string>());
            ct.limit = MetricsFromJson(c.at("limit"));
            ct.observedWorst = MetricsFromJson(c.at("observedWorst"));
            t.channels.push_back(std::move(ct));
        }
        out = std::move(t);
        return true;
    }
    catch (const std::exception& e)
    {
        if (error)
            *error = e.what();
        return false;
    }
}

} // namespace bhr::golden
