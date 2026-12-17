// Every saved field of BlackHoleParams (the timeline/preset/scenario "params" JSON, App/Timeline.cpp)
// and of post::PostProcessSettings (settings "post" and scenario "livePost", App/ScenarioIO.h)
// survives a write and a read with a non-default value, and a file missing keys (an older
// version's) leaves those fields at their defaults.
//
// The field lists are not repeated here: each test takes the writer's own output for the
// defaults, changes every leaf in it, reads that back and writes it again. A field the writer
// emits but the reader drops (or the reverse) fails. For BlackHoleParams a member count of the
// struct also catches a member added to the struct but not to the table.

#include <gtest/gtest.h>

#include "App/ScenarioIO.h"
#include "App/Timeline.h"
#include "BlackHole/BlackHoleParams.h"
#include "PostProcessCore/PostEffects.h"
#include "PostProcessCore/PostSettingsJson.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

using namespace bhr;
using json = nlohmann::json;

namespace {

// ---- aggregate member count (each element of a C array counts, by brace elision) ----------
struct AnyInit
{
    template<class T> operator T() const;   // unevaluated use only
};

template<class T, class... A>
constexpr std::size_t AggregateArity()
{
    if constexpr (requires { T{A{}..., AnyInit{}}; })
        return AggregateArity<T, A..., AnyInit>();
    else
        return sizeof...(A);
}

// ---- generic JSON mutation and comparison --------------------------------------------------
// A string leaf needs a different value the reader accepts; the caller knows which.
using StringMutator = std::string (*)(const std::string& key, const std::string& value);
// An empty array gets one element, so the element's fields are exercised too.
using ArrayFiller = json (*)(const std::string& key);

double OtherNumber(double v) { return v != 0.625 ? v * 0.5 + 0.3125 : 0.25; }

json Mutate(const json& j, const std::string& key, StringMutator str, ArrayFiller fill)
{
    if (j.is_boolean()) return !j.get<bool>();
    if (j.is_number_unsigned())
    {
        const uint64_t v = j.get<uint64_t>();
        return v > 0 ? v - 1 : v + 1;
    }
    if (j.is_number_integer())
    {
        const int64_t v = j.get<int64_t>();
        // A count whose range starts at 1 (the reader clamps it there) goes up instead.
        if (key == "vhsGenerations") return v + 1;
        return v > 0 ? v - 1 : v + 1;
    }
    if (j.is_number_float()) return OtherNumber(j.get<double>());
    if (j.is_string()) return str(key, j.get<std::string>());
    if (j.is_array())
    {
        if (j.empty()) return json::array({fill ? fill(key) : json()});
        json out = json::array();
        for (const json& e : j) out.push_back(Mutate(e, key, str, fill));
        return out;
    }
    if (j.is_object())
    {
        json out = json::object();
        for (auto it = j.begin(); it != j.end(); ++it) out[it.key()] = Mutate(*it, it.key(), str, fill);
        return out;
    }
    return j;
}

// Same structure and values; numbers to float precision (float fields go through a float).
void ExpectSameJson(const json& want, const json& got, const std::string& path)
{
    if (want.is_number() && got.is_number())
    {
        const double a = want.get<double>(), b = got.get<double>();
        EXPECT_NEAR(b, a, 1e-6 * std::max(1.0, std::abs(a))) << path;
        return;
    }
    ASSERT_EQ(want.type(), got.type()) << path << ": " << want.dump() << " vs " << got.dump();
    if (want.is_object())
    {
        EXPECT_EQ(want.size(), got.size()) << path << ": " << got.dump();
        for (auto it = want.begin(); it != want.end(); ++it)
        {
            const auto g = got.find(it.key());
            if (g == got.end()) { ADD_FAILURE() << path << "." << it.key() << " not written back"; continue; }
            ExpectSameJson(*it, *g, path + "." + it.key());
        }
    }
    else if (want.is_array())
    {
        ASSERT_EQ(want.size(), got.size()) << path;
        for (std::size_t i = 0; i < want.size(); ++i)
            ExpectSameJson(want[i], got[i], path + "[" + std::to_string(i) + "]");
    }
    else
        EXPECT_EQ(want, got) << path;
}

// Every leaf of `a` differs from the same leaf of `b` (the mutation really is non-default).
void ExpectEveryLeafDiffers(const json& a, const json& b, const std::string& path)
{
    if (a.is_object())
    {
        for (auto it = a.begin(); it != a.end(); ++it)
            if (b.contains(it.key())) ExpectEveryLeafDiffers(*it, b[it.key()], path + "." + it.key());
    }
    else if (a.is_array())
    {
        for (std::size_t i = 0; i < a.size() && i < b.size(); ++i)
            ExpectEveryLeafDiffers(a[i], b[i], path + "[" + std::to_string(i) + "]");
    }
    else
        EXPECT_NE(a, b) << path;
}

// ---- BlackHoleParams ------------------------------------------------------------------------
json ParamsJson(const BlackHoleParams& p) { return json::parse(Timeline::ParamsToJsonText(p)); }

std::string NoStrings(const std::string& key, const std::string& v)
{
    ADD_FAILURE() << "unexpected string field " << key;
    return v;
}

// ---- PostProcessSettings ----------------------------------------------------------------------
std::string OtherDriver(const std::string& v)
{
    for (int id = 0; id < post::kPostDriverCount; ++id)
    {
        const std::string n = post::PostDriverName(static_cast<uint8_t>(id));
        uint8_t back = 0;
        if (n != v && post::PostDriverFromName(n, back) && back == id) return n;
    }
    return v;
}

std::string PostStrings(const std::string& key, const std::string& v)
{
    if (key == "combine") return v == "sum" ? "max" : "sum";
    if (key == "trigger") return v == "time" ? "driver" : "time";
    if (key == "driver" || key == "severity") return OtherDriver(v);
    ADD_FAILURE() << "unexpected string field " << key;
    return v;
}

json PostFill(const std::string& key)
{
    if (key == "flareLights") return {{"uv", {0.25, 0.75}}, {"color", {1.5, 0.5, 0.25}}};
    if (key == "terms")
        return {{"driver", post::PostDriverName(0)}, {"weight", 0.75}, {"threshold", 0.125}, {"exponent", 2.0}};
    ADD_FAILURE() << "unexpected empty array " << key;
    return json();
}

json PostJson(bool on, const post::PostProcessSettings& s) { return PostToJson(on, s); }

} // namespace

TEST(JsonRoundTrip, EveryBlackHoleParamsFieldSurvives)
{
    const json def = ParamsJson(BlackHoleParams{});
    ASSERT_TRUE(def.is_object());
    const json want = Mutate(def, "", NoStrings, nullptr);
    ExpectEveryLeafDiffers(want, def, "params");

    BlackHoleParams p;
    ASSERT_TRUE(Timeline::ParamsFromJsonText(want.dump(), p));
    ExpectSameJson(want, ParamsJson(p), "params");
}

// Every member of the struct is either written (one key each; objColor is one key for its 3
// elements, which the arity counts one by one) or one of the runtime-only members, which are
// never saved: cameraVel, starfieldObserverPc, starfieldNearAddress, starfieldNearRadiusPc,
// starfieldNearBins, starfieldNearShiftPc, starfieldNearDriftRad. A new member fails here until it gets a table entry (or joins the list).
TEST(JsonRoundTrip, BlackHoleParamsTableCoversTheStruct)
{
    constexpr std::size_t kRuntimeOnly = 7;
    constexpr std::size_t kObjColorExtra = 2;
    const json def = ParamsJson(BlackHoleParams{});
    ASSERT_TRUE(def.contains("objColor"));
    ASSERT_EQ(def["objColor"].size(), 3u);
    EXPECT_EQ(AggregateArity<BlackHoleParams>(), def.size() + kObjColorExtra + kRuntimeOnly)
        << "BlackHoleParams has a member the timeline params table (App/Timeline.cpp Fields) does not save";
}

// An older file lacks newer keys: those fields keep their defaults, the rest is read.
TEST(JsonRoundTrip, BlackHoleParamsMissingKeysKeepDefaults)
{
    const json def = ParamsJson(BlackHoleParams{});
    const json full = Mutate(def, "", NoStrings, nullptr);
    json old = json::object();
    std::size_t i = 0;
    for (auto it = full.begin(); it != full.end(); ++it, ++i)
        if (i % 2 == 0) old[it.key()] = *it;
    ASSERT_GT(old.size(), 0u);
    ASSERT_LT(old.size(), full.size());

    BlackHoleParams p;
    ASSERT_TRUE(Timeline::ParamsFromJsonText(old.dump(), p));
    const json got = ParamsJson(p);
    for (auto it = full.begin(); it != full.end(); ++it)
        ExpectSameJson(old.contains(it.key()) ? *it : def[it.key()], got[it.key()], "params." + it.key());
}

TEST(JsonRoundTrip, EveryPostSettingsFieldSurvives)
{
    const json def = PostJson(false, post::PostProcessSettings{});
    ASSERT_TRUE(def.is_object());
    const json want = Mutate(def, "", PostStrings, PostFill);
    ExpectEveryLeafDiffers(want, def, "post");

    bool on = false;
    post::PostProcessSettings s;
    PostFromJson(want, on, s);
    ExpectSameJson(want, PostJson(on, s), "post");
}

TEST(JsonRoundTrip, PostSettingsMissingKeysKeepDefaults)
{
    const json def = PostJson(false, post::PostProcessSettings{});
    const json full = Mutate(def, "", PostStrings, PostFill);
    json old = json::object();
    std::size_t i = 0;
    for (auto it = full.begin(); it != full.end(); ++it, ++i)
        if (i % 2 == 1) old[it.key()] = *it;
    ASSERT_GT(old.size(), 0u);
    ASSERT_LT(old.size(), full.size());

    bool on = false;
    post::PostProcessSettings s;
    PostFromJson(old, on, s);
    const json got = PostJson(on, s);
    for (auto it = full.begin(); it != full.end(); ++it)
        ExpectSameJson(old.contains(it.key()) ? *it : def[it.key()], got[it.key()], "post." + it.key());
}
