// The near-star buffer (Universe/NearStars.h): binning, layout and the cache.

#include <fmt/format.h>
#include <gtest/gtest.h>

#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <set>
#include <string>

#include "Universe/NearStars.h"

using namespace bhr;
using namespace bhr::universe;

namespace {
const DVec3 kSun(8200.0, 0.0, 20.0);
}

TEST(UniverseNearStars, BinsCoverTheSphereAndAreOrdered)
{
    const int N = kNearStarBins;
    std::set<int> seen;
    for (int i = 0; i < 20000; ++i)
    {
        const double a = 6.2831853 * ((i * 0.6180339887) - std::floor(i * 0.6180339887));
        const double z = 1.0 - 2.0 * ((i + 0.5) / 20000.0);
        const double s = std::sqrt(1.0 - z * z);
        const int b = NearStarBin(DVec3(s * std::cos(a), s * std::sin(a), z), N);
        ASSERT_GE(b, 0);
        ASSERT_LT(b, 6 * N * N);
        seen.insert(b);
    }
    EXPECT_EQ(seen.size(), static_cast<size_t>(6 * N * N));     // every bin is reachable
    EXPECT_EQ(NearStarBin(DVec3(1, 0, 0), N) / (N * N), 0);
    EXPECT_EQ(NearStarBin(DVec3(-1, 0, 0), N) / (N * N), 1);
    EXPECT_EQ(NearStarBin(DVec3(0, 0, -1), N) / (N * N), 5);
}

TEST(UniverseNearStars, TheBufferHoldsEveryStarInTheBallOnceAndInItsBin)
{
    NearStarField f;
    NearStarBuffer b;
    const Galaxy mw = MilkyWay();
    const glm::dmat3 m = GalaxyToTier(mw);
    f.Build(mw, kSun, m, 30.0, kNearStarBins, b);

    // About 4/3 pi 30^3 * 0.0698 = 7900 stars.
    EXPECT_GT(b.count, 6000u);
    EXPECT_LT(b.count, 10000u);
    ASSERT_EQ(b.binStart.size(), static_cast<size_t>(6 * kNearStarBins * kNearStarBins + 2));
    EXPECT_EQ(b.binStart.front(), 0u);
    EXPECT_EQ(b.binStart.back(), b.count);
    for (size_t i = 0; i + 1 < b.binStart.size(); ++i)
        ASSERT_LE(b.binStart[i], b.binStart[i + 1]);

    // Each star is in the bin of its own direction, inside the radius, with a real luminosity.
    const size_t closeBin = static_cast<size_t>(6 * kNearStarBins * kNearStarBins);
    for (size_t bin = 0; bin + 1 < b.binStart.size(); ++bin)
        for (uint32_t s = b.binStart[bin]; s < b.binStart[bin + 1]; ++s)
        {
            const float* p = &b.stars[static_cast<size_t>(s) * 8];
            const DVec3 rel(p[0], p[1], p[2]);
            const double d = glm::length(rel);
            ASSERT_LE(d, 30.0 * 1.0001);
            if (bin == closeBin)
                ASSERT_GT(NearStarRadiusPc(p[3], p[4]) / d, kNearStarCloseRad);
            else
            {
                ASSERT_EQ(NearStarBin(rel / d, kNearStarBins), static_cast<int>(bin));
                ASSERT_LE(NearStarRadiusPc(p[3], p[4]) / d, kNearStarCloseRad);
            }
            ASSERT_GT(p[3], 0.0f);
            ASSERT_GT(p[4], 1000.0f);
        }
}

TEST(UniverseNearStars, StarsAreRealObjectsThatDoNotMoveWhenTheCameraDoes)
{
    NearStarField f;
    NearStarBuffer a, b;
    const Galaxy mw = MilkyWay();
    const glm::dmat3 m = GalaxyToTier(mw);
    f.Build(mw, kSun, m, 30.0, kNearStarBins, a);
    const DVec3 step = m[0] * 3.0;                        // 3 pc along the model x axis: -> in model coordinates
    f.Build(mw, kSun + DVec3(3.0, 0.0, 0.0), m, 30.0, kNearStarBins, b);

    // A star at position P (tier frame, relative to the first camera) is at P - step relative
    // to the second: find one star of `a` well inside both balls and check it is in `b`.
    int checked = 0;
    for (uint32_t i = 0; i < a.count && checked < 50; ++i)
    {
        const float* p = &a.stars[static_cast<size_t>(i) * 8];
        const DVec3 want = DVec3(p[0], p[1], p[2]) - step;
        if (glm::length(want) > 20.0) continue;
        bool found = false;
        for (uint32_t j = 0; j < b.count && !found; ++j)
        {
            const float* q = &b.stars[static_cast<size_t>(j) * 8];
            found = std::abs(q[0] - want.x) < 1e-4 && std::abs(q[1] - want.y) < 1e-4 && std::abs(q[2] - want.z) < 1e-4
                 && q[3] == p[3] && q[4] == p[4];
        }
        EXPECT_TRUE(found) << "star " << i;
        ++checked;
    }
    EXPECT_GE(checked, 50);
}

TEST(UniverseNearStars, ASmallMoveReusesTheGeneratedStars)
{
    NearStarField f;
    NearStarBuffer b;
    const Galaxy mw = MilkyWay();
    const glm::dmat3 m = GalaxyToTier(mw);
    f.Build(mw, kSun, m, 30.0, kNearStarBins, b);
    const uint32_t first = f.CacheRebuilds();
    for (int i = 0; i < 10; ++i)
        f.Build(mw, kSun + DVec3(0.5 * i, 0.0, 0.0), m, 30.0, kNearStarBins, b);     // up to 4.5 pc
    EXPECT_EQ(f.CacheRebuilds(), first);
    f.Build(mw, kSun + DVec3(40.0, 0.0, 0.0), m, 30.0, kNearStarBins, b);          // far enough to need new stars
    EXPECT_EQ(f.CacheRebuilds(), first + 1);
}

TEST(UniverseNearStars, AStarRightNextToTheCameraGoesInTheCloseList)
{
    // Camera next to a known star, at the distance where its disc looks 0.05 rad across.
    NearStarField f;
    NearStarBuffer b;
    const Galaxy mw = MilkyWay();
    const glm::dmat3 m = GalaxyToTier(mw);
    f.Build(mw, kSun, m, 30.0, kNearStarBins, b);
    ASSERT_GT(b.count, 0u);
    const float* p = &b.stars[0];
    const DVec3 star = kSun + glm::transpose(m) * DVec3(p[0], p[1], p[2]);
    const double step = NearStarRadiusPc(p[3], p[4]) / 0.05;      // it looks 0.05 rad across from here
    f.Build(mw, star + glm::transpose(m) * DVec3(step, 0.0, 0.0), m, 30.0, kNearStarBins, b);
    const size_t closeBin = static_cast<size_t>(6 * kNearStarBins * kNearStarBins);
    EXPECT_GE(b.binStart[closeBin + 1] - b.binStart[closeBin], 1u);
}

TEST(UniverseNearStars, NothingFarOutsideTheGalaxy)
{
    NearStarField f;
    NearStarBuffer b;
    const Galaxy mw = MilkyWay();
    f.Build(mw, DVec3(3.0e6, 0.0, 0.0), GalaxyToTier(mw), 30.0, kNearStarBins, b);
    EXPECT_EQ(b.count, 0u);
    EXPECT_EQ(b.binStart.back(), 0u);
}

TEST(UniverseNearStars, TheByteLayoutIsTheTableThenThe32ByteStars)
{
    NearStarField f;
    NearStarBuffer b;
    const Galaxy mw = MilkyWay();
    f.Build(mw, kSun, GalaxyToTier(mw), 10.0, kNearStarBins, b);
    ASSERT_GT(b.count, 0u);
    EXPECT_EQ(b.StarOffset() % 16, 0u);
    EXPECT_GE(b.StarOffset(), b.binStart.size() * 4);
    std::vector<unsigned char> bytes(b.ByteSize());
    b.Write(bytes.data());
    uint32_t last;
    std::memcpy(&last, bytes.data() + 4 * (b.binStart.size() - 1), 4);
    EXPECT_EQ(last, b.count);
    float first[8];
    std::memcpy(first, bytes.data() + b.StarOffset(), 32);
    for (int i = 0; i < 8; ++i)
        EXPECT_EQ(first[i], b.stars[i]);
}

TEST(UniverseNearStars, TheNearestStarIsAFewParsecsAway)
{
    NearStarField f;
    NearStarBuffer b;
    const Galaxy mw = MilkyWay();
    f.Build(mw, kSun, GalaxyToTier(mw), 30.0, kNearStarBins, b);
    double best = 1e9;
    for (uint32_t i = 0; i < b.count; ++i)
    {
        const float* p = &b.stars[static_cast<size_t>(i) * 8];
        const double d = glm::length(DVec3(p[0], p[1], p[2]));
        if (d < best)
        {
            best = d;
            if (std::getenv("BHR_PRINT_NEAREST"))
                fmt::print("nearest {:.9g} {:.9g} {:.9g} L {:.4g} T {:.5g}\n", p[0], p[1], p[2], p[3], p[4]);
        }
    }
    // Poisson with 0.0698 per pc^3: the nearest is at ~1.5 pc, essentially always under 5.
    EXPECT_GT(best, 0.0);
    EXPECT_LT(best, 5.0);
}

TEST(UniverseNearStars, TheNearestListIsSortedAndMatchesTheBuffer)
{
    NearStarField f;
    NearStarBuffer b;
    const Galaxy mw = MilkyWay();
    const glm::dmat3 m = GalaxyToTier(mw);
    f.Build(mw, kSun, m, 30.0, kNearStarBins, b);
    const auto list = f.Nearest(kSun, m, 8);
    ASSERT_EQ(list.size(), 8u);
    for (size_t i = 1; i < list.size(); ++i)
        EXPECT_LE(list[i - 1].distPc, list[i].distPc);

    double best = 1e30;                                   // the buffer's nearest star is the list's first
    for (uint32_t i = 0; i < b.count; ++i)
    {
        const float* p = &b.stars[static_cast<size_t>(i) * 8];
        best = std::min(best, glm::length(DVec3(p[0], p[1], p[2])));
    }
    EXPECT_NEAR(list[0].distPc, best, 1e-5);
    EXPECT_NEAR(glm::length(list[0].rel), list[0].distPc, 1e-9);

    std::set<std::string> names;
    for (const auto& s : list) names.insert(StarDesignation(s.id));
    EXPECT_EQ(names.size(), list.size());                 // distinct, and stable between calls
    EXPECT_EQ(StarDesignation(list[0].id), StarDesignation(f.Nearest(kSun, m, 1)[0].id));
}

TEST(UniverseNearStars, SpectralClassesFollowTemperature)
{
    EXPECT_EQ(SpectralClass(35000.0), 'O');
    EXPECT_EQ(SpectralClass(15000.0), 'B');
    EXPECT_EQ(SpectralClass(8000.0), 'A');
    EXPECT_EQ(SpectralClass(6500.0), 'F');
    EXPECT_EQ(SpectralClass(5772.0), 'G');
    EXPECT_EQ(SpectralClass(4500.0), 'K');
    EXPECT_EQ(SpectralClass(3000.0), 'M');
}

// A non-finite camera (a broken flight state) gets no stars and must not poison the cache: the
// next finite camera gets the stars a fresh field would give it.
TEST(UniverseNearStars, ANonFiniteCameraDoesNotPoisonTheCache)
{
    const Galaxy mw = MilkyWay();
    const glm::dmat3 m = GalaxyToTier(mw);
    NearStarField fresh, f;
    NearStarBuffer want, b;
    fresh.Build(mw, kSun, m, 30.0, kNearStarBins, want);
    ASSERT_GT(want.count, 0u);
    const double nan = std::nan("");
    f.Build(mw, DVec3(nan, 0.0, 0.0), m, 30.0, kNearStarBins, b);
    EXPECT_EQ(b.count, 0u);
    f.Build(mw, kSun, m, 30.0, kNearStarBins, b);
    EXPECT_EQ(b.count, want.count);
    f.Build(mw, DVec3(0.0, std::numeric_limits<double>::infinity(), 0.0), m, 30.0, kNearStarBins, b);
    EXPECT_EQ(b.count, 0u);
    f.Build(mw, kSun, m, 30.0, kNearStarBins, b);
    EXPECT_EQ(b.count, want.count);
}
