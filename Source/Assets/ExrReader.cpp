#include "Assets/ExrReader.h"

#include <ImfChannelList.h>
#include <ImfChromaticitiesAttribute.h>
#include <ImfDoubleAttribute.h>
#include <ImfFloatAttribute.h>
#include <ImfFloatVectorAttribute.h>
#include <ImfFrameBuffer.h>
#include <ImfHeader.h>
#include <ImfInputPart.h>
#include <ImfIntAttribute.h>
#include <ImfMatrixAttribute.h>
#include <ImfMultiPartInputFile.h>
#include <ImfStandardAttributes.h>
#include <ImfStringAttribute.h>
#include <ImfVecAttribute.h>
#include <ImfVersion.h>
#include <Imath/half.h>
#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <string_view>

namespace bhr::exr {

namespace {

// Attributes every scanline file carries or the writer sets from other fields.
constexpr std::array<std::string_view, 12> kStructural = {
    "channels", "compression", "dataWindow", "displayWindow", "lineOrder", "pixelAspectRatio",
    "screenWindowCenter", "screenWindowWidth", "name", "type", "chunkCount", "chromaticities"};

std::optional<AttributeValue> ToValue(const Imf::Attribute& a)
{
    if (const auto* s = dynamic_cast<const Imf::StringAttribute*>(&a)) return s->value();
    if (const auto* i = dynamic_cast<const Imf::IntAttribute*>(&a)) return i->value();
    if (const auto* f = dynamic_cast<const Imf::FloatAttribute*>(&a)) return f->value();
    if (const auto* d = dynamic_cast<const Imf::DoubleAttribute*>(&a)) return d->value();
    if (const auto* v = dynamic_cast<const Imf::V3dAttribute*>(&a))
        return Vec3d{v->value().x, v->value().y, v->value().z};
    if (const auto* m = dynamic_cast<const Imf::M44dAttribute*>(&a))
    {
        Mat44d out{};
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c)
                out[static_cast<std::size_t>(r * 4 + c)] = m->value()[r][c];
        return out;
    }
    if (const auto* fv = dynamic_cast<const Imf::FloatVectorAttribute*>(&a)) return fv->value();
    return std::nullopt;
}

Compression FromImf(Imf::Compression c)
{
    switch (c)
    {
    case Imf::NO_COMPRESSION:   return Compression::None;
    case Imf::ZIPS_COMPRESSION: return Compression::Zips;
    case Imf::PIZ_COMPRESSION:  return Compression::Piz;
    default:                    return Compression::Zip;
    }
}

PixelType FromImf(Imf::PixelType t)
{
    switch (t)
    {
    case Imf::HALF: return PixelType::Half;
    case Imf::UINT: return PixelType::Uint;
    default:        return PixelType::Float;
    }
}

Imf::PixelType ToImfType(PixelType t)
{
    switch (t)
    {
    case PixelType::Half: return Imf::HALF;
    case PixelType::Uint: return Imf::UINT;
    default:              return Imf::FLOAT;
    }
}

void ReadOnePart(Imf::InputPart& in, const Imf::Header& h, ReadPart& part)
{
    const Imath::Box2i dw = h.dataWindow();
    const int w = dw.max.x - dw.min.x + 1;
    const int hgt = dw.max.y - dw.min.y + 1;
    const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(hgt);
    if (h.hasName()) part.name = h.name();
    part.compression = FromImf(h.compression());
    if (Imf::hasChromaticities(h))
    {
        const Imf::Chromaticities& c = Imf::chromaticities(h);
        part.chromaticities = Chromaticities{c.red.x, c.red.y, c.green.x, c.green.y, c.blue.x, c.blue.y, c.white.x, c.white.y};
    }
    for (auto it = h.begin(); it != h.end(); ++it)
    {
        if (std::find(kStructural.begin(), kStructural.end(), std::string_view(it.name())) != kStructural.end())
            continue;
        if (auto v = ToValue(it.attribute())) part.attributes.push_back({it.name(), std::move(*v)});
    }

    // Read every channel in its stored type: half into a half buffer, then to float.
    std::vector<std::vector<Imath::half>> halves;
    halves.reserve(16);
    std::vector<std::size_t> halfOf;
    Imf::FrameBuffer fb;
    const std::ptrdiff_t origin = static_cast<std::ptrdiff_t>(dw.min.x) + static_cast<std::ptrdiff_t>(dw.min.y) * w;
    for (auto it = h.channels().begin(); it != h.channels().end(); ++it)
    {
        ReadChannel& c = part.channels.emplace_back();
        c.name = it.name();
        c.type = FromImf(it.channel().type);
        char* base = nullptr;
        std::size_t stride = 4;
        switch (c.type)
        {
        case PixelType::Half:
            halfOf.push_back(halves.size());
            halves.emplace_back(n);
            base = reinterpret_cast<char*>(halves.back().data());
            stride = 2;
            break;
        case PixelType::Float:
            halfOf.push_back(0);
            c.values.resize(n);
            base = reinterpret_cast<char*>(c.values.data());
            break;
        case PixelType::Uint:
            halfOf.push_back(0);
            c.uints.resize(n);
            base = reinterpret_cast<char*>(c.uints.data());
            break;
        }
        fb.insert(c.name, Imf::Slice(ToImfType(c.type), base - origin * static_cast<std::ptrdiff_t>(stride), stride,
                                     stride * static_cast<std::size_t>(w)));
    }
    in.setFrameBuffer(fb);
    in.readPixels(dw.min.y, dw.max.y);
    for (std::size_t i = 0; i < part.channels.size(); ++i)
    {
        ReadChannel& c = part.channels[i];
        if (c.type != PixelType::Half) continue;
        const auto& src = halves[halfOf[i]];
        c.values.resize(n);
        for (std::size_t k = 0; k < n; ++k) c.values[k] = static_cast<float>(src[k]);
    }
}

} // namespace

const ReadChannel* ReadPart::Find(std::string_view channel) const
{
    for (const ReadChannel& c : channels)
        if (c.name == channel) return &c;
    return nullptr;
}

const Attribute* ReadPart::FindAttribute(std::string_view attribute) const
{
    for (const Attribute& a : attributes)
        if (a.name == attribute) return &a;
    return nullptr;
}

const ReadPart* ReadImage::FindPart(std::string_view part) const
{
    for (const ReadPart& p : parts)
        if (p.name == part) return &p;
    return nullptr;
}

std::string ReadExr(const std::filesystem::path& path, ReadImage& out)
{
    out = {};
    try
    {
        Imf::MultiPartInputFile file(path.string().c_str());
        out.multiPart = file.parts() > 1;
        for (int i = 0; i < file.parts(); ++i)
        {
            const Imf::Header& h = file.header(i);
            const Imath::Box2i dw = h.dataWindow();
            const int w = dw.max.x - dw.min.x + 1, hgt = dw.max.y - dw.min.y + 1;
            if (i == 0) { out.width = w; out.height = hgt; }
            else if (w != out.width || hgt != out.height)
                return fmt::format("{}: part {} is {}x{}, part 0 is {}x{}", path.string(), i, w, hgt, out.width, out.height);
            Imf::InputPart in(file, i);
            ReadOnePart(in, h, out.parts.emplace_back());
        }
    }
    catch (const std::exception& e)
    {
        out = {};
        return fmt::format("{}: {}", path.string(), e.what());
    }
    return {};
}

std::vector<Part> PartsFrom(const ReadImage& in)
{
    std::vector<Part> parts;
    for (std::size_t i = 0; i < in.parts.size(); ++i)
    {
        const ReadPart& rp = in.parts[i];
        Part& p = parts.emplace_back();
        p.name = rp.name.empty() ? (i == 0 ? "beauty" : fmt::format("part{}", i)) : rp.name;
        p.compression = rp.compression;
        p.attributes = rp.attributes;
        p.chromaticities = rp.chromaticities;
        for (const ReadChannel& c : rp.channels)
        {
            Channel ch;
            ch.name = c.name;
            ch.type = c.type;
            if (c.type == PixelType::Uint)
                ch.data = reinterpret_cast<const std::byte*>(c.uints.data());
            else
                ch.data = reinterpret_cast<const std::byte*>(c.values.data());
            ch.pixelStride = 4;
            if (c.type == PixelType::Half) ch.source = PixelType::Float;
            p.channels.push_back(std::move(ch));
        }
    }
    return parts;
}

} // namespace bhr::exr

namespace bhr {

bool ReadExrChannels(const std::string& path, golden::Image& out, std::string* error)
{
    exr::ReadImage img;
    if (std::string err = exr::ReadExr(path, img); !err.empty())
    {
        if (error) *error = err;
        return false;
    }
    out = {};
    out.width = img.width;
    out.height = img.height;
    const std::size_t n = static_cast<std::size_t>(img.width) * static_cast<std::size_t>(img.height);
    for (const exr::ReadPart& p : img.parts)
        for (const exr::ReadChannel& rc : p.channels)
        {
            if (out.Find(rc.name) != nullptr)
            {
                if (error) *error = fmt::format("{}: channel '{}' appears in two parts", path, rc.name);
                return false;
            }
            golden::Channel c;
            c.name = rc.name;
            c.kind = golden::KindForChannel(rc.name, rc.type == exr::PixelType::Uint, rc.type == exr::PixelType::Float);
            c.data.resize(n);
            for (std::size_t k = 0; k < n; ++k) c.data[k] = rc.At(k);
            out.channels.push_back(std::move(c));
        }
    std::sort(out.channels.begin(), out.channels.end(),
              [](const golden::Channel& a, const golden::Channel& b) { return a.name < b.name; });
    return true;
}

} // namespace bhr
