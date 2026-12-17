#pragma once

// App/State/ExportSettings.h - the display picture's export settings (settings file
// "export", Renderer page and render mode's Save): the format and colour space of the
// picture F12 and render mode's "Save picture" write next to the linear EXR, and the paper
// white and peak of the HDR colour spaces. Plus the pure decisions around them: clamping,
// the options a picture is written with (an HDR output takes over the screenshot) and the
// preview's display transform on the CPU. The writers and the file name beside the EXR
// (image::PicturePathBeside) are Assets/ImageWrite.h; docs/Image-Export.md describes the files.

#include "App/State/SettingRanges.h"
#include "App/UserSettings.h"
#include "Assets/ImageWrite.h"

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace bhr {

struct PictureExportSettings
{
    image::PictureFormat format         = image::PictureFormat::Png;
    image::ColorSpace    color          = image::ColorSpace::Srgb;
    float                paperWhiteNits = 203.0f;    // BT.2408 reference white (PQ, HLG, scRGB)
    float                peakNits       = 1000.0f;
    // F12 on an HDR output: Rec.2020 PQ at the display's own paper white and peak instead of
    // `color` (the picture on screen has highlights above paper white then).
    bool                 hdrFollowsDisplay = true;
};

inline constexpr ValueRange kExportPaperWhite{10.0, 1000.0};
inline constexpr ValueRange kExportPeak{80.0, 10000.0};

// A valid combination: a format this build cannot write becomes PNG, a colour space the
// format cannot tag becomes sRGB, non-finite nits take the defaults, the nits are clamped to
// their ranges and the peak is at least the paper white.
[[nodiscard]] PictureExportSettings Sanitized(PictureExportSettings s);

// The settings file rows ("export" section). The format and colour space are stored by name
// (PictureFormatInfo::key, ColorSpaceInfo::key) through `keys`: Gather before a save,
// Scatter after a load (an unknown name keeps the current value; the result is Sanitized).
struct PictureExportKeys
{
    std::string format = "png";
    std::string color  = "srgb";
};
void AppendPictureExportRows(std::vector<settings::Row>& rows, PictureExportSettings& s, PictureExportKeys& keys);
void GatherPictureExport(const PictureExportSettings& s, PictureExportKeys& keys);
void ScatterPictureExport(const PictureExportKeys& keys, PictureExportSettings& s);

// Paper white and peak of the desktop's HDR output (DisplaySettings and the monitor).
struct HdrDisplayLevels
{
    float paperWhiteNits = 203.0f;
    float peakNits       = 1000.0f;
};

// The options a picture is written with. `hdrOutput` (the screenshot on an HDR output, with
// hdrFollowsDisplay): Rec.2020 PQ at those levels, in the chosen format when it carries PQ,
// else PNG. Linear and scRGB TIFF / JPEG XL files get float samples (unclamped HDR).
[[nodiscard]] image::PictureOptions PictureOptionsFor(const PictureExportSettings& s,
                                                      std::optional<HdrDisplayLevels> hdrOutput = std::nullopt);

// The headroom (peak / paper white) a picture for these options may use above paper white:
// the HDR colour spaces' levels, 1 for the SDR ones.
[[nodiscard]] float PictureHeadroom(const image::PictureOptions& o);

// "PNG (16-bit), sRGB" for toasts and the UI.
[[nodiscard]] std::string Describe(const image::PictureOptions& o);

// The preview's display transform (Composite/PreviewDisplay.hlsl, transform 0) on the CPU,
// in place on RGBA floats: exposure 2^EV, then Reinhard rolling off to `headroom`
// (1 = the SDR curve). Alpha becomes 1.
void ApplyExposureReinhard(std::span<float> rgba, float exposureEV, float headroom);

} // namespace bhr
