// The display picture's export settings: clamping, the settings rows, the options a picture
// is written with, and the preview's display transform on the CPU.

#include "App/State/ExportSettings.h"
#include "PostProcessCore/DisplayEncode.h"

#include <fmt/format.h>

#include <algorithm>
#include <cmath>

namespace bhr {

namespace {

bool CarriesPq(image::PictureFormat f)
{
    return image::Unsupported(f, image::ColorSpace::Rec2020Pq).empty();
}

float ClampNits(float v, float fallback, ValueRange r)
{
    if (!std::isfinite(v))
        v = fallback;
    return std::clamp(v, static_cast<float>(r.lo), static_cast<float>(r.hi));
}

} // namespace

PictureExportSettings Sanitized(PictureExportSettings s)
{
    const PictureExportSettings defaults;
    if (!image::IsAvailable(s.format))
        s.format = image::PictureFormat::Png;
    if (!image::Unsupported(s.format, s.color).empty())
        s.color = image::ColorSpace::Srgb;
    s.paperWhiteNits = ClampNits(s.paperWhiteNits, defaults.paperWhiteNits, kExportPaperWhite);
    s.peakNits       = ClampNits(s.peakNits, defaults.peakNits, kExportPeak);
    s.peakNits       = std::max(s.peakNits, s.paperWhiteNits);
    return s;
}

void AppendPictureExportRows(std::vector<settings::Row>& rows, PictureExportSettings& s, PictureExportKeys& keys)
{
    rows.push_back({"export", "format", &keys.format});
    rows.push_back({"export", "colorSpace", &keys.color});
    rows.push_back({"export", "paperWhite", &s.paperWhiteNits, kExportPaperWhite.lo, kExportPaperWhite.hi});
    rows.push_back({"export", "peakNits", &s.peakNits, kExportPeak.lo, kExportPeak.hi});
    rows.push_back({"export", "hdrFollowsDisplay", &s.hdrFollowsDisplay});
}

void GatherPictureExport(const PictureExportSettings& s, PictureExportKeys& keys)
{
    keys.format = std::string(image::Info(s.format).key);
    keys.color  = std::string(image::Info(s.color).key);
}

void ScatterPictureExport(const PictureExportKeys& keys, PictureExportSettings& s)
{
    s.format = image::ParsePictureFormat(keys.format).value_or(s.format);
    s.color  = image::ParseColorSpace(keys.color).value_or(s.color);
    s = Sanitized(s);
}

image::PictureOptions PictureOptionsFor(const PictureExportSettings& in, std::optional<HdrDisplayLevels> hdrOutput)
{
    const PictureExportSettings s = Sanitized(in);
    image::PictureOptions o;
    o.format = s.format;
    o.color  = s.color;
    o.levels = {.paperWhiteNits = s.paperWhiteNits, .peakNits = s.peakNits};
    if (hdrOutput && s.hdrFollowsDisplay)
    {
        o.color = image::ColorSpace::Rec2020Pq;
        if (!CarriesPq(o.format))
            o.format = image::PictureFormat::Png;
        const float paper = std::max(1.0f, hdrOutput->paperWhiteNits);
        o.levels = {.paperWhiteNits = paper, .peakNits = std::max(paper, hdrOutput->peakNits)};
    }
    const image::ColorSpaceInfo& ci = image::Info(o.color);
    o.floatSamples = (ci.transfer == image::Transfer::Linear || ci.floatOnly)
                     && (o.format == image::PictureFormat::Tiff || o.format == image::PictureFormat::Jxl);
    return o;
}

float PictureHeadroom(const image::PictureOptions& o)
{
    if (!image::Info(o.color).hdr)
        return 1.0f;
    return post::DisplayHeadroom(static_cast<float>(o.levels.peakNits), static_cast<float>(o.levels.paperWhiteNits));
}

std::string Describe(const image::PictureOptions& o)
{
    std::string text = fmt::format("{}, {}", image::Info(o.format).label, image::Info(o.color).label);
    if (image::Info(o.color).hdr)
        text += fmt::format(", paper white {:.0f} nits, peak {:.0f} nits", o.levels.paperWhiteNits, o.levels.peakNits);
    return text;
}

void ApplyExposureReinhard(std::span<float> rgba, float exposureEV, float headroom)
{
    const float scale = std::exp2(exposureEV);
    for (size_t i = 0; i + 3 < rgba.size(); i += 4)
    {
        const glm::vec3 c = post::TonemapReinhardH(glm::vec3(rgba[i], rgba[i + 1], rgba[i + 2]) * scale, headroom);
        rgba[i]     = c.x;
        rgba[i + 1] = c.y;
        rgba[i + 2] = c.z;
        rgba[i + 3] = 1.0f;
    }
}

} // namespace bhr
