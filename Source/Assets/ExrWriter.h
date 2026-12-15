#pragma once

// Assets/ExrWriter.h — multi-layer OpenEXR writer (clean export,
// extended to layers for post-processing). Writes a single
// scanline EXR whose channels are grouped into named layers via dotted channel
// names ("raw.R", "post.R", "closestR.Y", ...), the convention Blender/Nuke etc.
// read as layers.
//
// Used for: the always-present `raw` linear render, the `post` graded result
// (when post-processing was applied), and each debug/aux channel (hitMask,
// stepCount, closestR, ssaaCount, escapeDir) as its own layer when the debug
// layers are compiled in (NOT BHR_NO_DEBUG_LAYERS).
//
// Deliberately Vulkan-free (OpenEXR + std only) so it is unit-testable on the
// host and reusable by the headless "apply post to EXR" mode.

#include <cstdint>
#include <string>
#include <vector>

namespace bhr {

struct ExrLayer
{
    enum class Format
    {
        RGBA16F, // data = uint16_t[4] per pixel (IEEE-754 half), -> name.R/.G/.B/.A (HALF)
        R32F,    // data = float    per pixel                     -> name.Y          (FLOAT)
        R32U,    // data = uint32_t per pixel                     -> name.Y          (UINT)
    };

    std::string name;   // layer name; "" => the base R/G/B/A channels (no prefix)
    Format      format;
    const void* data;   // tightly packed, width*height elements of the format above
};

// Write all layers into one EXR at `path` (width x height). Returns false on any
// OpenEXR error. `metadata` is stored as the "comments" attribute if non-empty.
bool WriteMultiLayerExr(const std::string& path, uint32_t width, uint32_t height,
                        const std::vector<ExrLayer>& layers,
                        const std::string& metadata = "");

// Read the "comments" string attribute of an EXR header (the metadata written above).
// Returns false if the file cannot be opened or has no such attribute.
bool ReadExrComments(const std::string& path, std::string& comments);

} // namespace bhr
