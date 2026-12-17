#include "Assets/ExrWriter.h"

#include <Imath/half.h>
#include <ImfChannelList.h>
#include <ImfChromaticitiesAttribute.h>
#include <ImfCompression.h>
#include <ImfDoubleAttribute.h>
#include <ImfFloatAttribute.h>
#include <ImfFloatVectorAttribute.h>
#include <ImfFrameBuffer.h>
#include <ImfHeader.h>
#include <ImfInputFile.h>
#include <ImfIntAttribute.h>
#include <ImfMatrixAttribute.h>
#include <ImfMultiPartOutputFile.h>
#include <ImfOutputFile.h>
#include <ImfOutputPart.h>
#include <ImfPartType.h>
#include <ImfStandardAttributes.h>
#include <ImfStringAttribute.h>
#include <ImfVecAttribute.h>
#include <fmt/format.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <limits>
#include <memory>
#include <set>
#include <system_error>
#include <type_traits>

namespace bhr::exr {

namespace {

constexpr float kHalfMax = 65504.0f;

Imf::PixelType ToImf(PixelType t)
{
    switch (t)
    {
    case PixelType::Half:  return Imf::HALF;
    case PixelType::Float: return Imf::FLOAT;
    case PixelType::Uint:  return Imf::UINT;
    }
    return Imf::FLOAT;
}

Imf::Compression ToImf(Compression c)
{
    switch (c)
    {
    case Compression::None: return Imf::NO_COMPRESSION;
    case Compression::Zip:  return Imf::ZIP_COMPRESSION;
    case Compression::Zips: return Imf::ZIPS_COMPRESSION;
    case Compression::Piz:  return Imf::PIZ_COMPRESSION;
    }
    return Imf::ZIP_COMPRESSION;
}

std::size_t Bytes(PixelType t) { return t == PixelType::Half ? 2 : 4; }

void InsertAttribute(Imf::Header& h, const Attribute& a)
{
    std::visit(
        [&](const auto& v) {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, std::string>)
                h.insert(a.name, Imf::StringAttribute(v));
            else if constexpr (std::is_same_v<T, int>)
                h.insert(a.name, Imf::IntAttribute(v));
            else if constexpr (std::is_same_v<T, float>)
                h.insert(a.name, Imf::FloatAttribute(v));
            else if constexpr (std::is_same_v<T, double>)
                h.insert(a.name, Imf::DoubleAttribute(v));
            else if constexpr (std::is_same_v<T, Vec3d>)
                h.insert(a.name, Imf::V3dAttribute(Imath::V3d(v[0], v[1], v[2])));
            else if constexpr (std::is_same_v<T, Mat44d>)
                h.insert(a.name, Imf::M44dAttribute(Imath::M44d(v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8],
                                                                v[9], v[10], v[11], v[12], v[13], v[14], v[15])));
            else
                h.insert(a.name, Imf::FloatVectorAttribute(v));
        },
        a.value);
}

// One channel as the frame buffer sees it: the caller's memory, or a converted copy when the
// source type differs or values must be clamped into the finite range of the stored type.
struct Slot
{
    std::string            name;
    PixelType              type = PixelType::Float;
    const std::byte*       base = nullptr;
    std::size_t            stride = 0;
    std::vector<std::byte> owned;
};

Slot MakeSlot(const Channel& c, std::string name, std::size_t pixels)
{
    Slot s;
    s.name = std::move(name);
    s.type = c.type;
    s.base = c.data;
    s.stride = c.pixelStride;
    const PixelType src = c.source.value_or(c.type);
    auto own = [&] {
        s.owned.resize(pixels * Bytes(c.type));
        s.base = s.owned.data();
        s.stride = Bytes(c.type);
    };
    if (c.type == PixelType::Half && src == PixelType::Float)
    {
        own();
        for (std::size_t i = 0; i < pixels; ++i)
        {
            float v = 0.0f;
            std::memcpy(&v, c.data + i * c.pixelStride, sizeof v);
            if (!std::isnan(v)) v = std::clamp(v, -kHalfMax, kHalfMax);
            const std::uint16_t bits = FloatToHalfBits(v);
            std::memcpy(s.owned.data() + i * 2, &bits, 2);
        }
    }
    else if (c.type == PixelType::Half)
    {
        // Infinite half -> the largest finite half of the same sign (NaN is left alone).
        auto inf = [&](std::size_t i) {
            std::uint16_t b = 0;
            std::memcpy(&b, c.data + i * c.pixelStride, 2);
            return (b & 0x7FFFu) == 0x7C00u;
        };
        bool any = false;
        for (std::size_t i = 0; i < pixels && !any; ++i) any = inf(i);
        if (any)
        {
            own();
            for (std::size_t i = 0; i < pixels; ++i)
            {
                std::uint16_t b = 0;
                std::memcpy(&b, c.data + i * c.pixelStride, 2);
                if ((b & 0x7FFFu) == 0x7C00u) b = static_cast<std::uint16_t>(b - 1u);  // 0x7BFF / 0xFBFF
                std::memcpy(s.owned.data() + i * 2, &b, 2);
            }
        }
    }
    else if (c.type == PixelType::Float)
    {
        auto at = [&](std::size_t i) {
            float v = 0.0f;
            std::memcpy(&v, c.data + i * c.pixelStride, sizeof v);
            return v;
        };
        bool any = false;
        for (std::size_t i = 0; i < pixels && !any; ++i) any = std::isinf(at(i));
        if (any)
        {
            own();
            constexpr float kMax = std::numeric_limits<float>::max();
            for (std::size_t i = 0; i < pixels; ++i)
            {
                float v = at(i);
                if (std::isinf(v)) v = v > 0.0f ? kMax : -kMax;
                std::memcpy(s.owned.data() + i * 4, &v, 4);
            }
        }
    }
    return s;
}

std::string CheckInputs(int width, int height, std::span<const Part> parts)
{
    if (width <= 0 || height <= 0) return fmt::format("bad image size {}x{}", width, height);
    if (parts.empty()) return "no parts to write";
    std::set<std::string> partNames;
    for (const Part& p : parts)
    {
        if (p.name.empty()) return "a part has no name";
        if (!partNames.insert(p.name).second) return fmt::format("two parts are named '{}'", p.name);
        if (p.channels.empty()) return fmt::format("part '{}' has no channels", p.name);
        for (const Channel& c : p.channels)
        {
            if (c.data == nullptr || c.pixelStride == 0) return fmt::format("channel '{}' has no data", c.name);
            const PixelType src = c.source.value_or(c.type);
            if (src != c.type && !(c.type == PixelType::Half && src == PixelType::Float))
                return fmt::format("channel '{}': unsupported conversion", c.name);
        }
    }
    return {};
}

// The headers and frame buffers of the file, one per written part.
struct Layout
{
    std::vector<Imf::Header>       headers;
    std::vector<std::vector<Slot>> slots;
};

std::string BuildLayout(int width, int height, std::span<const Part> parts, bool single, Layout& out)
{
    const std::size_t pixels = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    const std::size_t n = single ? 1 : parts.size();
    out.headers.assign(n, Imf::Header(width, height));
    out.slots.assign(n, {});
    for (std::size_t pi = 0; pi < parts.size(); ++pi)
    {
        const Part& p = parts[pi];
        const std::size_t hi = single ? 0 : pi;
        Imf::Header& h = out.headers[hi];
        if (pi == 0 || !single)
        {
            h.compression() = ToImf(p.compression);
            if (p.chromaticities)
            {
                const Chromaticities& c = *p.chromaticities;
                Imf::addChromaticities(h, Imf::Chromaticities(Imath::V2f(c[0], c[1]), Imath::V2f(c[2], c[3]),
                                                              Imath::V2f(c[4], c[5]), Imath::V2f(c[6], c[7])));
            }
            if (!single)
            {
                h.setName(p.name);
                h.setType(Imf::SCANLINEIMAGE);
            }
        }
        for (const Attribute& a : p.attributes)
            if (h.find(a.name) == h.end())  // single part: the first part's value wins
                InsertAttribute(h, a);
        for (const Channel& c : p.channels)
        {
            std::string name = (single && pi > 0) ? p.name + "." + c.name : c.name;
            if (h.channels().findChannel(name) != nullptr)
                return fmt::format("channel '{}' appears twice", name);
            h.channels().insert(name, Imf::Channel(ToImf(c.type)));
            out.slots[hi].push_back(MakeSlot(c, std::move(name), pixels));
        }
    }
    return {};
}

Imf::FrameBuffer MakeFrameBuffer(const std::vector<Slot>& slots, int width)
{
    Imf::FrameBuffer fb;
    for (const Slot& s : slots)
        fb.insert(s.name, Imf::Slice(ToImf(s.type), const_cast<char*>(reinterpret_cast<const char*>(s.base)),
                                     s.stride, s.stride * static_cast<std::size_t>(width)));
    return fb;
}

} // namespace

std::uint16_t FloatToHalfBits(float v) { return Imath::half(v).bits(); }

float HalfBitsToFloat(std::uint16_t bits)
{
    Imath::half h;
    h.setBits(bits);
    return static_cast<float>(h);
}

std::string WriteExr(const std::filesystem::path& path, int width, int height, std::span<const Part> parts,
                     const WriteOptions& options)
{
    const std::string where = path.string();
    if (std::string err = CheckInputs(width, height, parts); !err.empty())
        return where + ": " + err;

    // Into a temporary file next to the target, renamed over it once complete: a crash, a kill
    // or a full disk never leaves a truncated file under the final name.
    std::filesystem::path tmp = path;
    tmp += ".tmp";
    std::error_code ec;
    try
    {
        Layout layout;
        if (std::string err = BuildLayout(width, height, parts, options.singlePart, layout); !err.empty())
            return where + ": " + err;
        const std::string tmpName = tmp.string();
        if (layout.headers.size() == 1)
        {
            Imf::OutputFile file(tmpName.c_str(), layout.headers[0]);
            file.setFrameBuffer(MakeFrameBuffer(layout.slots[0], width));
            file.writePixels(height);
        }
        else
        {
            Imf::MultiPartOutputFile file(tmpName.c_str(), layout.headers.data(), static_cast<int>(layout.headers.size()));
            for (std::size_t i = 0; i < layout.headers.size(); ++i)
            {
                Imf::OutputPart part(file, static_cast<int>(i));
                part.setFrameBuffer(MakeFrameBuffer(layout.slots[i], width));
                part.writePixels(height);
            }
        }
    }
    catch (const std::exception& e)
    {
        std::filesystem::remove(tmp, ec);
        return fmt::format("{}: {}", where, e.what());
    }
    std::filesystem::rename(tmp, path, ec);
    if (ec)
    {
        std::error_code ignored;
        std::filesystem::remove(tmp, ignored);
        return fmt::format("{}: cannot replace the file: {}", where, ec.message());
    }
    return {};
}

bool ReadExrComments(const std::string& path, std::string& comments)
{
    try
    {
        Imf::InputFile file(path.c_str());  // part 0 of a multi-part file
        const auto* a = file.header().findTypedAttribute<Imf::StringAttribute>("comments");
        if (!a)
            return false;
        comments = a->value();
        return true;
    }
    catch (const std::exception&)
    {
        return false;
    }
}

} // namespace bhr::exr

namespace bhr {

bool WriteMultiLayerExr(const std::string& path, uint32_t width, uint32_t height,
                        const std::vector<ExrLayer>& layers, const std::string& metadata)
{
    if (layers.empty()) return false;
    exr::Part part;
    part.name = "beauty";
    part.chromaticities = exr::kRec709;
    if (!metadata.empty()) part.attributes.push_back({"comments", metadata});
    for (const ExrLayer& l : layers)
    {
        const std::string p = l.name.empty() ? std::string() : l.name + ".";
        const auto* base = static_cast<const std::byte*>(l.data);
        switch (l.format)
        {
        case ExrLayer::Format::RGBA16F:
            for (int c = 0; c < 4; ++c)
                part.channels.push_back({p + "RGBA"[c], exr::PixelType::Half, base + c * 2, 8, {}});
            break;
        case ExrLayer::Format::R32F:
            part.channels.push_back({p + "Y", exr::PixelType::Float, base, 4, {}});
            break;
        case ExrLayer::Format::R32U:
            part.channels.push_back({p + "Y", exr::PixelType::Uint, base, 4, {}});
            break;
        }
    }
    const std::string err = exr::WriteExr(path, static_cast<int>(width), static_cast<int>(height),
                                          std::span(&part, 1), {.singlePart = true});
    if (!err.empty()) fmt::print(stderr, "EXR write failed: {}\n", err);
    return err.empty();
}

} // namespace bhr
