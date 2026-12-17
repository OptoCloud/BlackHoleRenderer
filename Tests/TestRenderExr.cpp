// The full render's EXR layout (Assets/RenderExr.h): what each data layer holds per hit
// class, untraced pixels, the beauty channels, the observer-frame direction, and the typed
// metadata attributes from the JSON block. CPU only.

#include "Assets/ExrReader.h"
#include "Assets/RenderExr.h"
#include "BlackHole/Codes.hlsli"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

using namespace bhr::exr;

namespace {

constexpr int kW = 4;
constexpr int kH = 3;
constexpr std::size_t kN = static_cast<std::size_t>(kW) * kH;

struct Targets
{
    std::vector<std::uint16_t> color = std::vector<std::uint16_t>(kN * 4);
    std::vector<std::uint32_t> hit = std::vector<std::uint32_t>(kN, 0u);
    std::vector<std::uint32_t> steps = std::vector<std::uint32_t>(kN, 0u);
    std::vector<float>         closest = std::vector<float>(kN, 0.0f);
    std::vector<std::uint32_t> ssaa = std::vector<std::uint32_t>(kN, 0u);
    std::vector<float>         esc = std::vector<float>(kN * 4, 0.0f);

    Targets()
    {
        for (std::size_t i = 0; i < kN; ++i)
        {
            color[i * 4 + 0] = FloatToHalfBits(static_cast<float>(i));
            color[i * 4 + 1] = FloatToHalfBits(0.5f);
            color[i * 4 + 2] = FloatToHalfBits(2.0f);
            color[i * 4 + 3] = FloatToHalfBits(1.0f);
            // The GPU leaves the straight camera ray in escapeDir for every class.
            esc[i * 4 + 0] = 0.6f;
            esc[i * 4 + 1] = 0.0f;
            esc[i * 4 + 2] = 0.8f;
            esc[i * 4 + 3] = 1.0f;
        }
        Set(0, HIT_ABSORBED, 1.44f, 120, 4);
        Set(1, HIT_ESCAPED, 6.5f, 300, 16);
        Set(2, HIT_ESCAPED | HIT_FLAG_SUB_MAXED, 3.1f, 900, 16);
        Set(3, HIT_MAXED, 2.9f, 4000, 4);
        Set(4, HIT_DISK, 5.0f, 200, 4);
        Set(5, HIT_ESCAPED, 40.0f, 0, 4);  // closed-form far field: no steps
        // Pixels 6.. stay untraced: the GPU clears every target to 0, closestR may hold junk.
        closest[7] = 1e30f;
    }

    void Set(std::size_t i, std::uint32_t mask, float r, std::uint32_t s, std::uint32_t n)
    {
        hit[i] = mask;
        closest[i] = r;
        steps[i] = s;
        ssaa[i] = n;
    }

    TraceTargets View() const { return {kW, kH, color, hit, steps, closest, ssaa, esc}; }
};

} // namespace

TEST(RenderExr, DataLayersHoldDefinedValuesPerHitClass)
{
    const Targets t;
    const RenderExr r(t.View(), {});
    const auto id = r.Layer("hit.id"), maxed = r.Layer("hit.maxed"), cr = r.Layer("closestR.Z");
    const auto ex = r.Layer("escapeDir.X"), ez = r.Layer("escapeDir.Z");
    const auto smp = r.Layer("samples.count"), st = r.Layer("steps.count");
    ASSERT_EQ(id.size(), kN);

    EXPECT_EQ(id[0], 1.0f);  // absorbed
    EXPECT_EQ(cr[0], 1.44f);
    EXPECT_EQ(ex[0], 0.0f);  // no exit direction unless escaped
    EXPECT_EQ(ez[0], 0.0f);

    EXPECT_EQ(id[1], 2.0f);
    EXPECT_EQ(ex[1], 0.6f);
    EXPECT_EQ(ez[1], 0.8f);
    EXPECT_EQ(maxed[1], 0.0f);

    EXPECT_EQ(id[2], 2.0f);  // the old 0x100 flag is its own layer, not part of the id
    EXPECT_EQ(maxed[2], 1.0f);
    EXPECT_EQ(st[2], 900.0f);
    EXPECT_EQ(smp[2], 16.0f);

    EXPECT_EQ(id[3], 3.0f);
    EXPECT_EQ(ex[3], 0.0f);
    EXPECT_EQ(id[4], 4.0f);
    EXPECT_EQ(ex[4], 0.0f);
    EXPECT_EQ(st[5], 0.0f);

    for (std::size_t i = 6; i < kN; ++i)  // untraced: every layer 0
    {
        EXPECT_EQ(id[i], 0.0f) << i;
        EXPECT_EQ(cr[i], 0.0f) << i;
        EXPECT_EQ(ex[i], 0.0f) << i;
        EXPECT_EQ(smp[i], 0.0f) << i;
    }
    EXPECT_TRUE(r.Layer("obsDir.X").empty());  // optional, off by default
}

TEST(RenderExr, PartsAreBeautyRgbThenDataAndRoundTrip)
{
    const Targets t;
    RenderExrOptions o;
    o.observerLayers = true;
    const RenderExr r(t.View(), o);
    const std::vector<Part> parts = r.Parts({{"comments", std::string("{}")}});
    ASSERT_EQ(parts.size(), 2u);
    const std::filesystem::path path = std::filesystem::temp_directory_path() / "bhr_test_render.exr";
    ASSERT_EQ(WriteExr(path, kW, kH, parts), "");

    ReadImage img;
    ASSERT_EQ(ReadExr(path, img), "");
    ASSERT_EQ(img.parts.size(), 2u);
    const ReadPart& b = img.parts[0];
    EXPECT_EQ(b.name, "beauty");
    ASSERT_EQ(b.channels.size(), 3u);  // R G B, no alpha
    EXPECT_EQ(b.Find("A"), nullptr);
    EXPECT_EQ(b.Find("R")->values[5], 5.0f);
    EXPECT_EQ(b.Find("B")->values[5], 2.0f);
    ASSERT_NE(b.FindAttribute("bhr:colorSpace"), nullptr);
    EXPECT_EQ(std::get<std::string>(b.FindAttribute("bhr:colorSpace")->value), "lin_rec709");
    EXPECT_NE(b.FindAttribute("comments"), nullptr);

    const ReadPart& d = img.parts[1];
    EXPECT_EQ(d.name, "data");
    for (const ReadChannel& c : d.channels) EXPECT_EQ(c.type, PixelType::Float) << c.name;
    EXPECT_EQ(d.Find("hit.id")->values[2], 2.0f);
    EXPECT_EQ(d.Find("hit.maxed")->values[2], 1.0f);
    EXPECT_NE(d.Find("obsDir.Z"), nullptr);
    EXPECT_NE(d.FindAttribute("bhr:hitClasses"), nullptr);
}

TEST(RenderExr, BeautyOnlyWithoutDataLayers)
{
    const Targets t;
    RenderExrOptions o;
    o.dataLayers = false;
    const RenderExr r(t.View(), o);
    const std::vector<Part> parts = r.Parts({});
    ASSERT_EQ(parts.size(), 1u);
    EXPECT_EQ(parts[0].name, "beauty");
}

TEST(RenderExr, PixelDirectionFollowsTheShaderPinhole)
{
    PinholeCamera cam;  // right +X, up +Y, forward -Z
    cam.fovY = 2.0 * std::atan(0.5);
    // Even size: the four centre pixels straddle the axis symmetrically.
    const Vec3d a = PixelDirection(cam, 4, 2, 1, 0), b = PixelDirection(cam, 4, 2, 2, 1);
    EXPECT_NEAR(a[0], -b[0], 1e-15);
    EXPECT_NEAR(a[1], -b[1], 1e-15);
    EXPECT_LT(a[0], 0.0);  // left of centre
    EXPECT_GT(a[1], 0.0);  // row 0 is the top
    // Top-left corner pixel of a 2x2 image with square pixels: tan(fov/2) = 0.5 at the edge,
    // the pixel centre is half way: (-0.25 * aspect, 0.25, -1).
    const Vec3d c = PixelDirection(cam, 2, 2, 0, 0);
    const double n = std::sqrt(0.25 * 0.25 * 2.0 + 1.0);
    EXPECT_NEAR(c[0], -0.25 / n, 1e-15);
    EXPECT_NEAR(c[1], 0.25 / n, 1e-15);
    EXPECT_NEAR(c[2], -1.0 / n, 1e-15);
}

TEST(RenderExr, MetadataJsonBecomesTypedAttributes)
{
    const nlohmann::json j = {
        {"exposureEV", 1.5},
        {"blackHole", {{"spin", 0.9}, {"diskEnabled", true}}},
        {"camera", {{"position", {1.0, 2.0, 3.0}}, {"name", "cam"}}},
        {"observer", {{"u", {1.0, 0.1, 0.2, 0.3}}}},
        {"empty", ""},
        {"none", nullptr},
    };
    const std::vector<Attribute> a = AttributesFromJson(j);
    auto find = [&](const std::string& n) -> const AttributeValue* {
        for (const Attribute& x : a)
            if (x.name == n) return &x.value;
        return nullptr;
    };
    ASSERT_NE(find("bhr:exposureEV"), nullptr);
    EXPECT_EQ(std::get<double>(*find("bhr:exposureEV")), 1.5);
    EXPECT_EQ(std::get<double>(*find("bhr:blackHole.spin")), 0.9);
    EXPECT_EQ(std::get<int>(*find("bhr:blackHole.diskEnabled")), 1);
    EXPECT_EQ(std::get<Vec3d>(*find("bhr:camera.position")), (Vec3d{1.0, 2.0, 3.0}));
    EXPECT_EQ(std::get<std::string>(*find("bhr:camera.name")), "cam");
    EXPECT_EQ(std::get<double>(*find("bhr:observer.u.3")), 0.3);
    EXPECT_EQ(find("bhr:empty"), nullptr);
    EXPECT_EQ(find("bhr:none"), nullptr);
}

TEST(RenderExr, MetadataTextGoesToCommentsAndTypedAttributes)
{
    const std::string text = R"({"job": {"gpu": "test gpu", "frame": 3}, "blackHole": {"horizon": 1.9}})";
    const std::vector<Attribute> a = MetadataAttributes(text);
    ASSERT_FALSE(a.empty());
    EXPECT_EQ(a[0].name, "comments");
    EXPECT_EQ(std::get<std::string>(a[0].value), text);  // verbatim, for the PostProcessor
    bool gpu = false, horizon = false;
    for (const Attribute& x : a)
    {
        gpu = gpu || (x.name == "bhr:job.gpu" && std::get<std::string>(x.value) == "test gpu");
        horizon = horizon || (x.name == "bhr:blackHole.horizon" && std::get<double>(x.value) == 1.9);
    }
    EXPECT_TRUE(gpu);
    EXPECT_TRUE(horizon);
    EXPECT_TRUE(MetadataAttributes("").empty());
    const std::vector<Attribute> free = MetadataAttributes("not json");
    ASSERT_EQ(free.size(), 1u);
    EXPECT_EQ(free[0].name, "comments");
}
