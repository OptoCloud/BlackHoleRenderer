#include "Utils/PixelConversion.h"

#include <gtest/gtest.h>
#ifdef BHR_SIMD
#include <hwy/targets.h>
#endif

#include <array>
#include <bit>
#include <random>
#include <stdexcept>
#include <vector>

namespace bhr::geo {
namespace {

void CheckConversions()
{
    // Every half encoding, plus one more pixel to force partial vectors.
    constexpr size_t pixels = 65536 / 4 + 1;
    std::vector<Half4> half(pixels);
    std::vector<float> rgba(pixels * 4);
    for (size_t i = 0; i < pixels; ++i)
    {
        std::array<uint16_t, 4> bits;
        for (size_t c = 0; c < 4; ++c)
            bits[c] = static_cast<uint16_t>(4*i+c);
        half[i] = std::bit_cast<Half4>(bits);
    }
    UnpackHalfPixels(half, rgba);
    for (size_t i = 0; i < rgba.size(); ++i)
    {
        const float expected = HalfBitsToFloat(static_cast<uint16_t>(i));
        ASSERT_EQ(std::bit_cast<uint32_t>(expected), std::bit_cast<uint32_t>(rgba[i])) << i;
    }

    std::mt19937 rng(42);
    for (auto& value : rgba)
        value = std::bit_cast<float>(static_cast<uint32_t>(rng()));
    // Even and odd halfway cases, overflow, smallest normal and underflow.
    rgba[0] = 1.f + 0x1p-11f;
    rgba[1] = 1.f + 3.f * 0x1p-11f;
    rgba[2] = 65520.f;
    rgba[3] = 0x1p-14f;
    rgba[4] = -0x1.fffffep-15f;
    rgba[5] = -0.f;
    rgba[6] = std::bit_cast<float>(0xffc01234u);

    std::vector<uint32_t> cube(pixels);
    PackHalfPixels(rgba, half);
    PackCubePixels(rgba, cube);
    for (size_t i = 0; i < pixels; ++i)
    {
        const auto bits = std::bit_cast<std::array<uint16_t, 4>>(half[i]);
        for (size_t c = 0; c < 4; ++c)
            ASSERT_EQ(FloatToHalfBits(rgba[4*i+c]), bits[c]) << i << " channel " << c;
        ASSERT_EQ(PackB10G11R11(rgba[4*i], rgba[4*i+1], rgba[4*i+2]), cube[i]) << i;
    }
}

TEST(PixelConversion, MatchesScalarOnEverySupportedTarget)
{
#ifdef BHR_SIMD
    struct RestoreTargets {
        ~RestoreTargets() { hwy::SetSupportedTargetsForTest(0); }
    } restore;
    for (const auto target : hwy::SupportedAndGeneratedTargets())
    {
        SCOPED_TRACE(hwy::TargetName(target));
        hwy::SetSupportedTargetsForTest(target);
        ASSERT_NO_FATAL_FAILURE(CheckConversions());
    }
#else
    CheckConversions();
#endif
}

TEST(PixelConversion, ValidatesBufferSizes)
{
    std::array<float, 3> partial{};
    std::array<Half4, 1> half{};
    std::array<uint32_t, 1> cube{};
    EXPECT_THROW(PackHalfPixels(partial, half), std::invalid_argument);
    EXPECT_THROW(PackCubePixels(partial, cube), std::invalid_argument);
    EXPECT_THROW(UnpackHalfPixels(half, partial), std::invalid_argument);
    PackHalfPixels({}, {});
    PackCubePixels({}, {});
    UnpackHalfPixels({}, {});
}

} // namespace
} // namespace bhr::geo
