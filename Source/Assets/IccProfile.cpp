// Assets/IccProfile.cpp - see IccProfile.h. Layout per ICC.1:2022 (v4.3): 128-byte header,
// tag table, tag data, every element big-endian and 4-byte aligned.

#include "Assets/IccProfile.h"

#include <cmath>
#include <string_view>

namespace bhr::image {

namespace {

class Writer
{
public:
    void U8(uint8_t v) { m_bytes.push_back(v); }
    void U16(uint32_t v)
    {
        U8(static_cast<uint8_t>(v >> 8));
        U8(static_cast<uint8_t>(v));
    }
    void U32(uint32_t v)
    {
        U16(v >> 16);
        U16(v & 0xFFFFu);
    }
    void S15(double v) { U32(static_cast<uint32_t>(ToS15Fixed16(v))); }
    void Sig(std::string_view s)
    {
        for (char c : s)
            U8(static_cast<uint8_t>(c));
    }
    void Zeros(size_t n) { m_bytes.insert(m_bytes.end(), n, 0); }
    void Align4()
    {
        while (m_bytes.size() % 4 != 0)
            U8(0);
    }
    void PutU32(size_t at, uint32_t v)
    {
        for (int i = 0; i < 4; ++i)
            m_bytes[at + static_cast<size_t>(i)] = static_cast<uint8_t>(v >> (24 - 8 * i));
    }
    [[nodiscard]] size_t Size() const { return m_bytes.size(); }
    std::vector<uint8_t>& Bytes() { return m_bytes; }

private:
    std::vector<uint8_t> m_bytes;
};

// One tag's data, written into its own buffer (the table needs offsets and sizes first).
using TagData = std::vector<uint8_t>;

TagData Mluc(std::string_view ascii)
{
    Writer w;
    w.Sig("mluc");
    w.U32(0);
    w.U32(1);  // one record
    w.U32(12); // record size
    w.Sig("enUS");
    w.U32(static_cast<uint32_t>(ascii.size() * 2));
    w.U32(28); // offset of the string from the tag start
    for (char c : ascii)
        w.U16(static_cast<uint8_t>(c)); // UTF-16BE of ASCII
    return std::move(w.Bytes());
}

TagData XyzTag(const Vec3& xyz)
{
    Writer w;
    w.Sig("XYZ ");
    w.U32(0);
    for (double v : xyz)
        w.S15(v);
    return std::move(w.Bytes());
}

TagData Sf32(const Mat3& m)
{
    Writer w;
    w.Sig("sf32");
    w.U32(0);
    for (const Vec3& row : m)
        for (double v : row)
            w.S15(v);
    return std::move(w.Bytes());
}

TagData Para(Transfer t)
{
    Writer w;
    w.Sig("para");
    w.U32(0);
    if (t == Transfer::Srgb)
    {
        // Y = (aX + b)^g for X >= d, else cX: the IEC 61966-2-1 decode.
        w.U16(3);
        w.U16(0);
        w.S15(2.4);
        w.S15(1.0 / 1.055);
        w.S15(0.055 / 1.055);
        w.S15(1.0 / 12.92);
        w.S15(0.04045);
    }
    else
    {
        w.U16(0); // Y = X^g, g = 1
        w.U16(0);
        w.S15(1.0);
    }
    return std::move(w.Bytes());
}

std::string_view Description(ColorSpace c)
{
    switch (c)
    {
    case ColorSpace::Srgb: return "sRGB IEC61966-2.1 (BlackHoleRenderer)";
    case ColorSpace::DisplayP3: return "Display P3 (BlackHoleRenderer)";
    case ColorSpace::LinearRec709: return "Linear Rec.709 (BlackHoleRenderer)";
    case ColorSpace::LinearRec2020: return "Linear Rec.2020 (BlackHoleRenderer)";
    case ColorSpace::ScRgb: return "scRGB linear (BlackHoleRenderer)";
    case ColorSpace::Rec2020Pq:
    case ColorSpace::Rec2020Hlg: break;
    }
    return "";
}

} // namespace

int32_t ToS15Fixed16(double v) { return static_cast<int32_t>(std::lround(v * 65536.0)); }

std::vector<uint8_t> BuildIccProfile(ColorSpace color)
{
    const ColorSpaceInfo& info = Info(color);
    if (info.transfer == Transfer::Pq || info.transfer == Transfer::Hlg)
        return {};

    const PrimariesXy& p = PrimariesOf(info.primaries);
    const Mat3 chad = BradfordAdaptation(WhiteXyz(p.white), kIccD50);
    const Mat3 toPcs = Multiply(chad, RgbToXyz(p));
    const Vec3 r = {toPcs[0][0], toPcs[1][0], toPcs[2][0]};
    const Vec3 g = {toPcs[0][1], toPcs[1][1], toPcs[2][1]};
    const Vec3 b = {toPcs[0][2], toPcs[1][2], toPcs[2][2]};

    struct Tag { std::string_view sig; TagData data; };
    const TagData trc = Para(info.transfer);
    const std::array<Tag, 10> tags = {{
        {"desc", Mluc(Description(color))},
        {"cprt", Mluc("No copyright, use freely")},
        {"wtpt", XyzTag(kIccD50)},
        {"chad", Sf32(chad)},
        {"rXYZ", XyzTag(r)},
        {"gXYZ", XyzTag(g)},
        {"bXYZ", XyzTag(b)},
        {"rTRC", trc},
        {"gTRC", trc},
        {"bTRC", trc},
    }};

    Writer w;
    // Header (128 bytes).
    w.U32(0); // size, patched below
    w.U32(0); // preferred CMM
    w.U32(0x04300000u); // version 4.3
    w.Sig("mntr");
    w.Sig("RGB ");
    w.Sig("XYZ ");
    for (uint32_t v : {2026u, 12u, 17u, 0u, 0u, 0u}) // creation date: fixed, so output is deterministic
        w.U16(v);
    w.Sig("acsp");
    w.U32(0); // platform
    w.U32(0); // flags
    w.U32(0); // manufacturer
    w.U32(0); // model
    w.Zeros(8); // attributes
    w.U32(0); // rendering intent: perceptual
    for (double v : kIccD50)
        w.S15(v);
    w.U32(0);    // creator
    w.Zeros(16); // profile ID (zero = not computed, allowed)
    w.Zeros(28); // reserved

    // Tag table; identical data (the three TRCs) is stored once.
    w.U32(static_cast<uint32_t>(tags.size()));
    const size_t tableAt = w.Size();
    w.Zeros(tags.size() * 12);
    std::array<uint32_t, tags.size()> offsets{};
    for (size_t i = 0; i < tags.size(); ++i)
    {
        size_t same = i;
        for (size_t j = 0; j < i; ++j)
            if (tags[j].data == tags[i].data)
            {
                same = j;
                break;
            }
        if (same != i)
        {
            offsets[i] = offsets[same];
            continue;
        }
        w.Align4();
        offsets[i] = static_cast<uint32_t>(w.Size());
        for (uint8_t byte : tags[i].data)
            w.U8(byte);
    }
    w.Align4();
    for (size_t i = 0; i < tags.size(); ++i)
    {
        const size_t at = tableAt + i * 12;
        const std::string_view s = tags[i].sig;
        w.PutU32(at, (static_cast<uint32_t>(static_cast<uint8_t>(s[0])) << 24) |
                         (static_cast<uint32_t>(static_cast<uint8_t>(s[1])) << 16) |
                         (static_cast<uint32_t>(static_cast<uint8_t>(s[2])) << 8) |
                         static_cast<uint32_t>(static_cast<uint8_t>(s[3])));
        w.PutU32(at + 4, offsets[i]);
        w.PutU32(at + 8, static_cast<uint32_t>(tags[i].data.size()));
    }
    w.PutU32(0, static_cast<uint32_t>(w.Size()));
    return std::move(w.Bytes());
}

} // namespace bhr::image
