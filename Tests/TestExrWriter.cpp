// The EXR writer and reader (Assets/ExrWriter.h, Assets/ExrReader.h): part order, channel
// names and types, exact values, row order, typed attributes, clamping, single-part
// flattening, atomic writes and error text. Everything is written to a temporary folder and
// read back with OpenEXR; no GPU.

#include "Assets/ExrReader.h"
#include "Assets/ExrWriter.h"
#include "Assets/ImageLoader.h"

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <span>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace bhr;
using namespace bhr::exr;

namespace {

constexpr int kW = 7;
constexpr int kH = 5;
constexpr std::size_t kN = static_cast<std::size_t>(kW) * kH;

fs::path TempDir()
{
    const fs::path d = fs::temp_directory_path() / "bhr_test_exr";
    fs::create_directories(d);
    return d;
}

template <typename T>
Channel Ch(std::string name, PixelType type, const std::vector<T>& v, std::size_t stride = sizeof(T))
{
    return {std::move(name), type, reinterpret_cast<const std::byte*>(v.data()), stride, {}};
}

// A synthetic render: interleaved half RGB beauty, and a data part with a float, a vector and
// a uint channel. Every pixel holds a value unique to its position, so row order shows.
struct Synthetic
{
    std::vector<std::uint16_t> rgb = std::vector<std::uint16_t>(kN * 3);
    std::vector<float>         z   = std::vector<float>(kN);
    std::vector<float>         dir = std::vector<float>(kN * 3);
    std::vector<std::uint32_t> id  = std::vector<std::uint32_t>(kN);

    Synthetic()
    {
        for (std::size_t i = 0; i < kN; ++i)
        {
            rgb[i * 3 + 0] = FloatToHalfBits(static_cast<float>(i));         // R = pixel index
            rgb[i * 3 + 1] = FloatToHalfBits(-0.5f * static_cast<float>(i));  // negative values survive
            rgb[i * 3 + 2] = FloatToHalfBits(1.0f);
            z[i] = 1.0f + 1e-6f * static_cast<float>(i);                      // float precision survives
            dir[i * 3 + 0] = 0.1f * static_cast<float>(i);
            dir[i * 3 + 1] = 0.0f;
            dir[i * 3 + 2] = -1.0f;
            id[i] = 0x104u + static_cast<std::uint32_t>(i);
        }
        // Range edges in the first row: 65504 stays, +-inf in half becomes +-65504.
        rgb[1 * 3 + 2] = FloatToHalfBits(65504.0f);
        rgb[2 * 3 + 2] = 0x7C00u;  // +inf
        rgb[3 * 3 + 2] = 0xFC00u;  // -inf
        z[4] = std::numeric_limits<float>::infinity();
    }

    std::vector<Part> Parts() const
    {
        Part beauty;
        beauty.name = "beauty";
        beauty.compression = Compression::Piz;
        beauty.chromaticities = kRec709;
        // Given in B, R, G order on purpose: the file stores them sorted.
        beauty.channels = {Ch("B", PixelType::Half, rgb, 6), Ch("R", PixelType::Half, rgb, 6),
                           Ch("G", PixelType::Half, rgb, 6)};
        beauty.channels[0].data += 4;
        beauty.channels[2].data += 2;
        beauty.attributes = {{"comments", std::string(R"({"camera":{"fovYDeg":60}})")},
                             {"bhr:spin", 0.9},
                             {"bhr:frame", 12},
                             {"bhr:gamma", 1.5f},
                             {"bhr:position", Vec3d{1.0, -2.0, 3.5}},
                             {"bhr:worldToCamera", Mat44d{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 4, 5, 6, 1}},
                             {"bhr:list", std::vector<float>{1.0f, 2.0f}}};
        Part data;
        data.name = "data";
        data.channels = {Ch("closestR.Z", PixelType::Float, z),
                         Ch("escapeDir.X", PixelType::Float, dir, 12), Ch("escapeDir.Y", PixelType::Float, dir, 12),
                         Ch("escapeDir.Z", PixelType::Float, dir, 12), Ch("hit.id", PixelType::Uint, id)};
        data.channels[2].data += 4;
        data.channels[3].data += 8;
        return {beauty, data};
    }
};

template <typename T>
const T* Attr(const ReadPart& p, std::string_view name)
{
    const Attribute* a = p.FindAttribute(name);
    return a ? std::get_if<T>(&a->value) : nullptr;
}

} // namespace

TEST(ExrWriter, MultiPartRoundTripKeepsOrderNamesTypesValuesAndAttributes)
{
    const Synthetic s;
    const std::vector<Part> parts = s.Parts();
    const fs::path path = TempDir() / "multi.exr";
    ASSERT_EQ(WriteExr(path, kW, kH, parts), "");
    EXPECT_FALSE(fs::exists(fs::path(path).concat(".tmp")));

    ReadImage img;
    ASSERT_EQ(ReadExr(path, img), "");
    EXPECT_TRUE(img.multiPart);
    EXPECT_EQ(img.width, kW);
    EXPECT_EQ(img.height, kH);
    ASSERT_EQ(img.parts.size(), 2u);
    EXPECT_EQ(img.parts[0].name, "beauty");  // parts keep the written order
    EXPECT_EQ(img.parts[1].name, "data");

    const ReadPart& b = img.parts[0];
    ASSERT_EQ(b.channels.size(), 3u);  // no alpha
    EXPECT_EQ(b.channels[0].name, "B");  // sorted within the part
    EXPECT_EQ(b.channels[1].name, "G");
    EXPECT_EQ(b.channels[2].name, "R");
    EXPECT_EQ(b.compression, Compression::Piz);
    ASSERT_TRUE(b.chromaticities.has_value());
    EXPECT_EQ(*b.chromaticities, kRec709);
    for (const ReadChannel& c : b.channels) EXPECT_EQ(c.type, PixelType::Half);
    for (std::size_t i = 0; i < kN; ++i)
    {
        EXPECT_EQ(b.Find("R")->values[i], static_cast<float>(i)) << i;  // (0,0) is the top-left pixel
        EXPECT_EQ(b.Find("G")->values[i], -0.5f * static_cast<float>(i)) << i;
    }
    EXPECT_EQ(b.Find("B")->values[0], 1.0f);
    EXPECT_EQ(b.Find("B")->values[1], 65504.0f);
    EXPECT_EQ(b.Find("B")->values[2], 65504.0f);   // +inf clamped
    EXPECT_EQ(b.Find("B")->values[3], -65504.0f);  // -inf clamped

    ASSERT_NE(Attr<std::string>(b, "comments"), nullptr);
    EXPECT_EQ(*Attr<std::string>(b, "comments"), R"({"camera":{"fovYDeg":60}})");
    ASSERT_NE(Attr<double>(b, "bhr:spin"), nullptr);
    EXPECT_EQ(*Attr<double>(b, "bhr:spin"), 0.9);
    EXPECT_EQ(*Attr<int>(b, "bhr:frame"), 12);
    EXPECT_EQ(*Attr<float>(b, "bhr:gamma"), 1.5f);
    EXPECT_EQ(*Attr<Vec3d>(b, "bhr:position"), (Vec3d{1.0, -2.0, 3.5}));
    EXPECT_EQ((*Attr<Mat44d>(b, "bhr:worldToCamera"))[12], 4.0);
    EXPECT_EQ(*Attr<std::vector<float>>(b, "bhr:list"), (std::vector<float>{1.0f, 2.0f}));

    const ReadPart& d = img.parts[1];
    std::vector<std::string> names;
    for (const ReadChannel& c : d.channels) names.push_back(c.name);
    EXPECT_EQ(names, (std::vector<std::string>{"closestR.Z", "escapeDir.X", "escapeDir.Y", "escapeDir.Z", "hit.id"}));
    EXPECT_EQ(d.compression, Compression::Zip);
    EXPECT_FALSE(d.chromaticities.has_value());
    EXPECT_EQ(d.Find("closestR.Z")->type, PixelType::Float);
    EXPECT_EQ(d.Find("hit.id")->type, PixelType::Uint);
    for (std::size_t i = 0; i < kN; ++i)
    {
        if (i != 4) EXPECT_EQ(d.Find("closestR.Z")->values[i], s.z[i]) << i;
        EXPECT_EQ(d.Find("escapeDir.X")->values[i], s.dir[i * 3]) << i;
        EXPECT_EQ(d.Find("escapeDir.Z")->values[i], -1.0f) << i;
        EXPECT_EQ(d.Find("hit.id")->uints[i], 0x104u + i) << i;
    }
    EXPECT_EQ(d.Find("closestR.Z")->values[4], std::numeric_limits<float>::max());  // inf clamped
}

TEST(ExrWriter, SinglePartReadersSeeTheBeautyAndTheComments)
{
    const Synthetic s;
    const fs::path path = TempDir() / "multi_part0.exr";
    ASSERT_EQ(WriteExr(path, kW, kH, s.Parts()), "");
    // The PostProcessor's loader (RgbaInputFile) reads part 0; alpha is filled with 1.
    const HdrImage im = ImageLoader::Load(path.string());
    ASSERT_EQ(im.width, kW);
    ASSERT_EQ(im.height, kH);
    EXPECT_EQ(im.pixels[5 * 4 + 0], 5.0f);
    EXPECT_EQ(im.pixels[5 * 4 + 3], 1.0f);
    std::string comments;
    ASSERT_TRUE(ReadExrComments(path.string(), comments));
    EXPECT_EQ(comments, R"({"camera":{"fovYDeg":60}})");
}

TEST(ExrWriter, SinglePartFlattensWithPartPrefixes)
{
    const Synthetic s;
    const fs::path path = TempDir() / "single.exr";
    ASSERT_EQ(WriteExr(path, kW, kH, s.Parts(), {.singlePart = true}), "");
    ReadImage img;
    ASSERT_EQ(ReadExr(path, img), "");
    EXPECT_FALSE(img.multiPart);
    ASSERT_EQ(img.parts.size(), 1u);
    const ReadPart& p = img.parts[0];
    std::vector<std::string> names;
    for (const ReadChannel& c : p.channels) names.push_back(c.name);
    EXPECT_EQ(names, (std::vector<std::string>{"B", "G", "R", "data.closestR.Z", "data.escapeDir.X", "data.escapeDir.Y",
                                               "data.escapeDir.Z", "data.hit.id"}));
    EXPECT_EQ(p.compression, Compression::Piz);  // part 0 decides
    EXPECT_NE(p.FindAttribute("comments"), nullptr);
    EXPECT_EQ(p.Find("data.hit.id")->uints[3], 0x107u);
}

TEST(ExrWriter, FloatSourceIsConvertedToHalfAndClamped)
{
    std::vector<float> v(kN, 0.25f);
    v[0] = 1e6f;
    v[1] = -std::numeric_limits<float>::infinity();
    Part p;
    p.name = "beauty";
    p.channels = {{"Y", PixelType::Half, reinterpret_cast<const std::byte*>(v.data()), 4, PixelType::Float}};
    const fs::path path = TempDir() / "convert.exr";
    ASSERT_EQ(WriteExr(path, kW, kH, std::span(&p, 1)), "");
    ReadImage img;
    ASSERT_EQ(ReadExr(path, img), "");
    const ReadChannel& c = img.parts[0].channels[0];
    EXPECT_EQ(c.type, PixelType::Half);
    EXPECT_EQ(c.values[0], 65504.0f);
    EXPECT_EQ(c.values[1], -65504.0f);
    EXPECT_EQ(c.values[2], 0.25f);
}

TEST(ExrWriter, CopyThroughKeepsEveryPartBitExact)
{
    const Synthetic s;
    const fs::path a = TempDir() / "copy_in.exr", b = TempDir() / "copy_out.exr";
    ASSERT_EQ(WriteExr(a, kW, kH, s.Parts()), "");
    ReadImage in;
    ASSERT_EQ(ReadExr(a, in), "");
    std::vector<Part> parts = PartsFrom(in);
    parts[0].attributes.push_back({"bhr:note", std::string("added")});
    ASSERT_EQ(WriteExr(b, kW, kH, parts), "");
    ReadImage out;
    ASSERT_EQ(ReadExr(b, out), "");
    ASSERT_EQ(out.parts.size(), in.parts.size());
    for (std::size_t p = 0; p < in.parts.size(); ++p)
    {
        EXPECT_EQ(out.parts[p].name, in.parts[p].name);
        EXPECT_EQ(out.parts[p].compression, in.parts[p].compression);
        ASSERT_EQ(out.parts[p].channels.size(), in.parts[p].channels.size());
        for (std::size_t c = 0; c < in.parts[p].channels.size(); ++c)
        {
            EXPECT_EQ(out.parts[p].channels[c].type, in.parts[p].channels[c].type);
            EXPECT_EQ(out.parts[p].channels[c].values, in.parts[p].channels[c].values);
            EXPECT_EQ(out.parts[p].channels[c].uints, in.parts[p].channels[c].uints);
        }
    }
    EXPECT_NE(out.parts[0].FindAttribute("bhr:note"), nullptr);
    EXPECT_NE(out.parts[0].FindAttribute("comments"), nullptr);
}

TEST(ExrWriter, OverwriteIsAtomicAndFailuresNameThePath)
{
    const Synthetic s;
    const fs::path path = TempDir() / "atomic.exr";
    ASSERT_EQ(WriteExr(path, kW, kH, s.Parts()), "");
    ASSERT_EQ(WriteExr(path, kW, kH, s.Parts()), "");  // replaces the existing file
    EXPECT_FALSE(fs::exists(fs::path(path).concat(".tmp")));

    const fs::path missing = TempDir() / "no_such_folder" / "x.exr";
    const std::string err = WriteExr(missing, kW, kH, s.Parts());
    EXPECT_NE(err.find("x.exr"), std::string::npos) << err;
    EXPECT_FALSE(fs::exists(missing));

    // Bad input is refused before anything is written.
    std::vector<Part> dup = s.Parts();
    dup[1].name = "beauty";
    const fs::path never = TempDir() / "never.exr";
    EXPECT_NE(WriteExr(never, kW, kH, dup).find("two parts"), std::string::npos);
    EXPECT_FALSE(fs::exists(never));
    EXPECT_NE(WriteExr(never, 0, kH, s.Parts()), "");

    ReadImage img;
    EXPECT_NE(ReadExr(TempDir() / "does_not_exist.exr", img).find("does_not_exist.exr"), std::string::npos);
}

TEST(ExrWriter, GoldenReaderFlattensPartsAndKeepsKinds)
{
    const Synthetic s;
    const fs::path path = TempDir() / "golden.exr";
    ASSERT_EQ(WriteExr(path, kW, kH, s.Parts()), "");
    golden::Image g;
    std::string err;
    ASSERT_TRUE(ReadExrChannels(path.string(), g, &err)) << err;
    ASSERT_NE(g.Find("R"), nullptr);
    EXPECT_EQ(g.Find("R")->kind, golden::ChannelKind::Hdr);
    EXPECT_EQ(g.Find("closestR.Z")->kind, golden::ChannelKind::Float);
    EXPECT_EQ(g.Find("hit.id")->kind, golden::ChannelKind::Count);
    EXPECT_EQ(g.Find("hit.id")->data[2], static_cast<float>(0x106));
}
