#pragma once

// PostProcessor/PictureOutput.h - what one graded frame is written to: the input EXR carried
// through (every part, attribute and the JSON, plus the grade in bhr:post), the display
// picture (Assets/ImageWrite.h: format and colour space from the command line, tagged) and
// the 8-bit legacy PNG (--png). The graded picture never goes into an EXR.

#include "Assets/ImageWrite.h"
#include "PostProcessCore/PostSettings.h"
#include "Utils/Half.h"

#include <cstdint>
#include <string>
#include <vector>

namespace bhr::post {

struct FrameOutputs
{
    std::string exrPath;       // the input carried through; "" = none
    std::string picturePath;   // the display picture; "" = none
    std::string pngPath;       // --png, 8-bit with the grade's gamma; "" = none
};

// False after printing the error to stderr.
bool WriteOutputs(const std::string& inPath, const FrameOutputs& out, uint32_t w, uint32_t h,
                  const std::vector<geo::Half4>& graded, const PostProcessSettings& r, const image::PictureOptions& picture);

} // namespace bhr::post
