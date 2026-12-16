// The CPU-drawn start-up screen (Renderer/BootScreen.h): black and white, a bar, text.

#include <fmt/format.h>
#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <vector>

#include "Renderer/BootScreen.h"

using namespace bhr;

namespace {
constexpr uint32_t kWhite = 0xFFFFFFFFu;

size_t WhiteInRow(const std::vector<uint32_t>& px, uint32_t w, uint32_t row)
{
    size_t n = 0;
    for (uint32_t x = 0; x < w; ++x) n += px[static_cast<size_t>(row) * w + x] == kWhite;
    return n;
}
} // namespace

TEST(BootScreen, IsBlackAndWhiteWithTextAroundTheBar)
{
    boot::ScreenState s;
    s.lines = {"A", "SparseTransport"};
    s.done = 3; s.expected = 10; s.before = 0.3f; s.share = 0.1f;
    std::vector<uint32_t> px;
    boot::DrawScreen(px, 1920, 1080, s);
    ASSERT_EQ(px.size(), 1920u * 1080u);
    EXPECT_EQ(px[0], 0xFF000000u);                                   // black corners
    EXPECT_EQ(px[1920u * 1080u - 1], 0xFF000000u);
    size_t white = 0, other = 0;
    for (uint32_t p : px)
    {
        if (p == kWhite) ++white;
        const uint32_t r = p & 0xFFu, g = (p >> 8) & 0xFFu, b = (p >> 16) & 0xFFu;
        if (r != g || g != b) ++other;
    }
    EXPECT_GT(white, 5000u);
    EXPECT_EQ(other, 0u);                                            // greys only: no colour anywhere
}

TEST(BootScreen, TheBarIsABorderedFrameOfConsoleBlocksAboutHalfTheScreenWide)
{
    boot::ScreenState a, b;
    a.lines = b.lines = {"X"};
    a.expected = b.expected = 10;
    a.before = 0.2f; b.before = 0.9f; a.share = b.share = 0.05f;
    std::vector<uint32_t> pa, pb;
    boot::DrawScreen(pa, 1920, 1080, a);
    boot::DrawScreen(pb, 1920, 1080, b);
    const uint32_t row = 1080 / 2;
    EXPECT_GT(WhiteInRow(pb, 1920, row), WhiteInRow(pa, 1920, row) + 200);     // more blocks lit

    // The frame (border) spans about half the screen width.
    uint32_t lo = 1920, hi = 0;
    for (uint32_t x = 0; x < 1920; ++x)
        if (pa[row * 1920 + x] == kWhite) { lo = std::min(lo, x); hi = std::max(hi, x); }
    EXPECT_NEAR(static_cast<double>(hi - lo + 1), 1536.0, 60.0);       // 80% of the width

    // The first block of the full bar: its width and height are 1 : 2 (a console cell).
    uint32_t x0 = lo + 1;
    while (x0 < hi && pb[row * 1920 + x0] != kWhite) ++x0;                   // past the left border into block 0
    while (x0 < hi && pb[row * 1920 + x0] == kWhite && pb[row * 1920 + x0 - 1] == kWhite) --x0;   // (stay on the block)
    // Walk right across the block 0 (white run), then down its column.
    uint32_t bx = lo + 1;
    while (bx < hi && pb[row * 1920 + bx] == kWhite) ++bx;                   // skip the border
    while (bx < hi && pb[row * 1920 + bx] != kWhite) ++bx;                   // black padding
    uint32_t runStart = bx;
    while (bx < hi && pb[row * 1920 + bx] == kWhite) ++bx;
    const uint32_t blockW = bx - runStart;
    uint32_t top = row, bottom = row;
    while (pb[(top - 1) * 1920 + runStart] == kWhite) --top;
    while (pb[(bottom + 1) * 1920 + runStart] == kWhite) ++bottom;
    const uint32_t blockH = bottom - top + 1;
    EXPECT_NEAR(static_cast<double>(blockH) / static_cast<double>(blockW), 2.0, 0.2);
}

// Look-dev hook: BHR_BOOT_SCREEN_OUT=<file.ppm> writes the screen (1920x1080, 6 of 14 done) for a look.
TEST(BootScreen, OptionalDumpForLookDev)
{
    const char* out = std::getenv("BHR_BOOT_SCREEN_OUT");
    if (!out || !*out)
        GTEST_SKIP() << "set BHR_BOOT_SCREEN_OUT to dump the screen";
    boot::ScreenState s;
    s.lines = {"GenerateSamples", "SparseTransportF32"};
    s.done = 6; s.expected = 14; s.before = 0.45f; s.share = 0.12f;
    std::vector<uint32_t> px;
    boot::DrawScreen(px, 1920, 1080, s);
    FILE* f = std::fopen(out, "wb");
    ASSERT_TRUE(f);
    fmt::print(f, "P6\n1920 1080\n255\n");
    for (uint32_t p : px) { const unsigned char c[3] = {static_cast<unsigned char>(p & 0xFF), static_cast<unsigned char>((p >> 8) & 0xFF), static_cast<unsigned char>((p >> 16) & 0xFF)}; std::fwrite(c, 1, 3, f); }
    std::fclose(f);
}
