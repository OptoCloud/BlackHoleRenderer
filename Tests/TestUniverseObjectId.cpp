// Universe/ObjectId.h: stable across runs and platforms, unique, kind recoverable.

#include "Universe/ObjectId.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <unordered_set>

using namespace bhr::universe;

// Golden values, checked against an independent Python transcription of the hash. A change here
// changes every saved id, so only update them on purpose. Integer-only hashing, so MSVC and GCC
// must agree bit for bit.
TEST(UniverseObjectId, GoldenValues)
{
    static_assert(MakeObjectId(Kind::Star, Tier::Galaxy, Cell{0, 0, 0}, 0).Valid());
    EXPECT_EQ(MakeObjectId(Kind::Star, Tier::Galaxy, Cell{0, 0, 0}, 0).value, 0x11aa1e16d68600d8ull);
    EXPECT_EQ(MakeObjectId(Kind::Star, Tier::Galaxy, Cell{820, -3, 2}, 17, 0x1234).value, 0x175eb2589249b708ull);
    EXPECT_EQ(MakeObjectId(Kind::Planet, Tier::System, Cell{0, 0, 0}, 3, 0xabcdef).value, 0x2417fccc4247bd69ull);
    EXPECT_EQ(MakeObjectId(Kind::GalaxyPoint, Tier::Universe, Cell{-5, 9, -1000000000000}, 2).value, 0x4abdf00c535b73faull);
    EXPECT_EQ(MakeObjectId(Kind::BlackHole, Tier::System, Cell{0, 0, 0}, 0).value, 0x51d8d8da87677247ull);
}

TEST(UniverseObjectId, PureFunction)
{
    const Cell c{12, -7, 99};
    EXPECT_EQ(MakeObjectId(Kind::Moon, Tier::Body, c, 4, 77), MakeObjectId(Kind::Moon, Tier::Body, c, 4, 77));
    // Every input matters.
    const ObjectId base = MakeObjectId(Kind::Moon, Tier::Body, c, 4, 77);
    EXPECT_NE(base, MakeObjectId(Kind::Planet, Tier::Body, c, 4, 77));
    EXPECT_NE(base, MakeObjectId(Kind::Moon, Tier::System, c, 4, 77));
    EXPECT_NE(base, MakeObjectId(Kind::Moon, Tier::Body, Cell{12, -7, 98}, 4, 77));
    EXPECT_NE(base, MakeObjectId(Kind::Moon, Tier::Body, c, 5, 77));
    EXPECT_NE(base, MakeObjectId(Kind::Moon, Tier::Body, c, 4, 78));
    // Swapped axes are a different cell.
    EXPECT_NE(MakeObjectId(Kind::Star, Tier::Galaxy, Cell{1, 2, 3}, 0), MakeObjectId(Kind::Star, Tier::Galaxy, Cell{3, 2, 1}, 0));
}

TEST(UniverseObjectId, KindIsRecoverable)
{
    for (int k = 0; k < kKindCount; ++k)
    {
        const Kind kind = static_cast<Kind>(k);
        for (uint32_t i = 0; i < 100; ++i)
        {
            const ObjectId id = MakeObjectId(kind, Tier::Galaxy, Cell{int64_t{i}, -int64_t{i}, 3}, i, i * 31u);
            ASSERT_TRUE(id.Valid());
            ASSERT_EQ(KindOf(id), kind);
        }
    }
    EXPECT_FALSE(KindOf(ObjectId{}).has_value());
    EXPECT_FALSE(KindOf(ObjectId{~uint64_t{0}}).has_value());
    EXPECT_STREQ(KindName(Kind::BlackHole), "BlackHole");
}

// A million ids over every kind, all tiers, neighbouring cells and indices, and a few scopes:
// no two equal (the chance of one is about 1e-6 for a 60-bit hash).
TEST(UniverseObjectId, NoCollisionsInAMillion)
{
    std::unordered_set<uint64_t> seen;
    seen.reserve(1'100'000);
    constexpr std::array tiers{Tier::Universe, Tier::Galaxy, Tier::System, Tier::Body};
    size_t n = 0;
    for (int k = 0; k < kKindCount; ++k)
        for (const Tier t : tiers)
            for (int64_t x = -5; x < 5; ++x)
                for (int64_t y = -5; y < 5; ++y)
                    for (int64_t z = -2; z < 3; ++z)
                        for (uint32_t i = 0; i < 20; ++i)
                            for (uint64_t scope : {uint64_t{0}, uint64_t{1}, uint64_t{0x9e3779b97f4a7c15ull}, uint64_t{2}, uint64_t{3}})
                            {
                                const auto id = MakeObjectId(static_cast<Kind>(k), t, Cell{x, y, z}, i, scope);
                                ASSERT_TRUE(seen.insert(id.value).second) << "collision at sample " << n;
                                ++n;
                            }
    EXPECT_EQ(n, size_t{5 * 4 * 10 * 10 * 5 * 20 * 5});
}
