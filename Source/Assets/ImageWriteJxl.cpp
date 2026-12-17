// Assets/ImageWriteJxl.cpp - JPEG XL through libjxl. The colour space goes into the
// codestream's own colour encoding (RGB, D65, primaries sRGB / P3 / BT.2100, transfer
// sRGB / linear / PQ / HLG), so no ICC profile is needed. 16-bit integer samples, or 32-bit
// float for the linear spaces and scRGB; lossless by default (modular, original profile).
//
// intensity_target (nits of signal 1.0): PQ 10000, HLG the peak, linear paper white,
// scRGB 80, sRGB / P3 the libjxl default.

#include "Assets/ImageWriteDetail.h"

#include <jxl/encode.h>
#include <jxl/encode_cxx.h>
#include <jxl/thread_parallel_runner.h>
#include <jxl/thread_parallel_runner_cxx.h>

#include <fmt/format.h>

#include <algorithm>

namespace bhr::image::detail {

namespace {

JxlColorEncoding ColorEncoding(ColorSpace c)
{
    const ColorSpaceInfo& ci = Info(c);
    JxlColorEncoding e{};
    e.color_space = JXL_COLOR_SPACE_RGB;
    e.white_point = JXL_WHITE_POINT_D65;
    switch (ci.primaries)
    {
    case Primaries::Rec709: e.primaries = JXL_PRIMARIES_SRGB; break;
    case Primaries::DisplayP3: e.primaries = JXL_PRIMARIES_P3; break;
    case Primaries::Rec2020: e.primaries = JXL_PRIMARIES_2100; break;
    }
    switch (ci.transfer)
    {
    case Transfer::Srgb: e.transfer_function = JXL_TRANSFER_FUNCTION_SRGB; break;
    case Transfer::Linear: e.transfer_function = JXL_TRANSFER_FUNCTION_LINEAR; break;
    case Transfer::Pq: e.transfer_function = JXL_TRANSFER_FUNCTION_PQ; break;
    case Transfer::Hlg: e.transfer_function = JXL_TRANSFER_FUNCTION_HLG; break;
    }
    e.rendering_intent = JXL_RENDERING_INTENT_RELATIVE;
    return e;
}

float IntensityTarget(const PictureOptions& o, float libDefault)
{
    switch (o.color)
    {
    case ColorSpace::Rec2020Pq: return 10000.0f;
    case ColorSpace::Rec2020Hlg: return static_cast<float>(o.levels.peakNits);
    case ColorSpace::LinearRec709:
    case ColorSpace::LinearRec2020: return static_cast<float>(o.levels.paperWhiteNits);
    case ColorSpace::ScRgb: return 80.0f;
    case ColorSpace::Srgb:
    case ColorSpace::DisplayP3: break;
    }
    return libDefault;
}

} // namespace

std::string EncodeJxl(const EncodedImage& img, const PictureOptions& o, std::vector<uint8_t>& out)
{
    JxlEncoderPtr enc = JxlEncoderMake(nullptr);
    JxlThreadParallelRunnerPtr runner =
        JxlThreadParallelRunnerMake(nullptr, JxlThreadParallelRunnerDefaultNumWorkerThreads());
    if (!enc || !runner)
        return "libjxl: cannot create the encoder";
    if (JxlEncoderSetParallelRunner(enc.get(), JxlThreadParallelRunner, runner.get()) != JXL_ENC_SUCCESS)
        return "libjxl: cannot set the thread runner";

    const bool lossless = !(o.jxlDistance > 0.0f);
    JxlBasicInfo info;
    JxlEncoderInitBasicInfo(&info);
    info.xsize = static_cast<uint32_t>(img.width);
    info.ysize = static_cast<uint32_t>(img.height);
    info.num_color_channels = 3;
    info.num_extra_channels = 0;
    info.alpha_bits = 0;
    info.bits_per_sample = img.isFloat ? 32 : 16;
    info.exponent_bits_per_sample = img.isFloat ? 8 : 0;
    info.uses_original_profile = lossless ? JXL_TRUE : JXL_FALSE;
    info.intensity_target = IntensityTarget(o, info.intensity_target);
    if (JxlEncoderSetBasicInfo(enc.get(), &info) != JXL_ENC_SUCCESS)
        return "libjxl: basic info rejected";
    const JxlColorEncoding ce = ColorEncoding(o.color);
    if (JxlEncoderSetColorEncoding(enc.get(), &ce) != JXL_ENC_SUCCESS)
        return "libjxl: colour encoding rejected";

    JxlEncoderFrameSettings* fs = JxlEncoderFrameSettingsCreate(enc.get(), nullptr);
    if (lossless)
        JxlEncoderSetFrameLossless(fs, JXL_TRUE);
    else
        JxlEncoderSetFrameDistance(fs, o.jxlDistance);
    JxlEncoderFrameSettingsSetOption(fs, JXL_ENC_FRAME_SETTING_EFFORT, std::clamp(o.jxlEffort, 1, 9));

    const JxlPixelFormat pf = {3, img.isFloat ? JXL_TYPE_FLOAT : JXL_TYPE_UINT16, JXL_NATIVE_ENDIAN, 0};
    const void* data = img.isFloat ? static_cast<const void*>(img.f32.data()) : static_cast<const void*>(img.u16.data());
    const size_t bytes = img.isFloat ? img.f32.size() * sizeof(float) : img.u16.size() * sizeof(uint16_t);
    if (JxlEncoderAddImageFrame(fs, &pf, data, bytes) != JXL_ENC_SUCCESS)
        return fmt::format("libjxl: frame rejected (error {})", static_cast<int>(JxlEncoderGetError(enc.get())));
    JxlEncoderCloseInput(enc.get());

    out.resize(64 * 1024);
    uint8_t* next = out.data();
    size_t avail = out.size();
    JxlEncoderStatus status = JXL_ENC_NEED_MORE_OUTPUT;
    while (status == JXL_ENC_NEED_MORE_OUTPUT)
    {
        status = JxlEncoderProcessOutput(enc.get(), &next, &avail);
        if (status == JXL_ENC_NEED_MORE_OUTPUT)
        {
            const size_t used = static_cast<size_t>(next - out.data());
            out.resize(out.size() * 2);
            next = out.data() + used;
            avail = out.size() - used;
        }
    }
    if (status != JXL_ENC_SUCCESS)
    {
        out.clear();
        return fmt::format("libjxl: encoding failed (error {})", static_cast<int>(JxlEncoderGetError(enc.get())));
    }
    out.resize(static_cast<size_t>(next - out.data()));
    return {};
}

} // namespace bhr::image::detail
