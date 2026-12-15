// The star catalog of the procedural sky (Sky/SkyGenCore.h): what the GPU sky bake and
// the SkyPreview tool are fed.

#include <gtest/gtest.h>

#include "Sky/SkyGenCore.h"

#include <cmath>

using namespace bhr;
using namespace bhr::sky;

// Same count and seed, same stars: scenes and renders are reproducible.
TEST(SkyGen, CatalogIsDeterministicForSeed)
{
    const auto a = GenerateStarCatalog(3000, 7u);
    const auto b = GenerateStarCatalog(3000, 7u);
    ASSERT_EQ(a.size(), b.size());
    for (size_t i = 0; i < a.size(); ++i)
    {
        EXPECT_EQ(a[i].dir.x, b[i].dir.x);
        EXPECT_EQ(a[i].brightness, b[i].brightness);
        EXPECT_EQ(a[i].color.y, b[i].color.y);
    }
    const auto c = GenerateStarCatalog(3000, 8u);
    ASSERT_FALSE(c.empty());
    EXPECT_NE(a[0].dir.x, c[0].dir.x);
}

// Every star is a usable light: a unit direction, finite positive brightness, finite
// non-negative colour. (One NaN star would poison the lensed sky near the photon ring.)
TEST(SkyGen, CatalogStarsAreFiniteUnitDirections)
{
    const auto stars = GenerateStarCatalog(20000, 1u);
    ASSERT_GT(stars.size(), 10000u);
    for (const CatalogStar& s : stars)
    {
        ASSERT_NEAR(glm::length(s.dir), 1.0f, 1e-4f);
        ASSERT_TRUE(std::isfinite(s.brightness));
        ASSERT_GT(s.brightness, 0.0f);
        ASSERT_TRUE(std::isfinite(s.color.x) && std::isfinite(s.color.y) && std::isfinite(s.color.z));
        ASSERT_GE(std::min(s.color.x, std::min(s.color.y, s.color.z)), 0.0f);
    }
}
