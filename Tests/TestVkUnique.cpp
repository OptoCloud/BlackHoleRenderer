// VkUnique (Renderer/VkUnique.h): ownership of one handle, checked with a fake handle and a
// counting deleter, so no device is needed. Every destroy is recorded; a handle destroyed
// twice or never shows up in the log.

#include "Renderer/VkUnique.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <type_traits>
#include <utility>
#include <vector>

using namespace bhr;

namespace {

using FakeHandle = unsigned long long;   // 0 is the null handle, like VK_NULL_HANDLE

struct RecordingDeleter
{
    std::vector<FakeHandle>* log = nullptr;
    void operator()(FakeHandle h) const { log->push_back(h); }
};

using Unique = VkUnique<FakeHandle, RecordingDeleter>;

static_assert(!std::is_copy_constructible_v<Unique>);
static_assert(!std::is_copy_assignable_v<Unique>);
static_assert(std::is_nothrow_move_constructible_v<Unique>);
static_assert(std::is_nothrow_move_assignable_v<Unique>);
static_assert(!std::is_copy_constructible_v<UniquePipeline>);
static_assert(std::is_nothrow_move_constructible_v<UniquePipeline>);

} // namespace

TEST(VkUnique, DefaultIsEmptyAndDestroysNothing)
{
    std::vector<FakeHandle> log;
    {
        Unique u;
        EXPECT_FALSE(u);
        EXPECT_EQ(u.get(), FakeHandle{});
        u.reset();
    }
    EXPECT_TRUE(log.empty());
}

TEST(VkUnique, DestructorDestroysOnce)
{
    std::vector<FakeHandle> log;
    {
        Unique u(7, RecordingDeleter{&log});
        EXPECT_TRUE(u);
        EXPECT_EQ(u.get(), 7u);
    }
    EXPECT_EQ(log, (std::vector<FakeHandle>{7}));
}

TEST(VkUnique, ResetIsIdempotent)
{
    std::vector<FakeHandle> log;
    {
        Unique u(3, RecordingDeleter{&log});
        u.reset();
        u.reset();
        EXPECT_FALSE(u);
    }
    EXPECT_EQ(log, (std::vector<FakeHandle>{3}));
}

TEST(VkUnique, MoveConstructionTransfersOwnership)
{
    std::vector<FakeHandle> log;
    {
        Unique a(5, RecordingDeleter{&log});
        Unique b(std::move(a));
        EXPECT_FALSE(a);   // NOLINT(bugprone-use-after-move): the moved-from state is the point
        EXPECT_EQ(b.get(), 5u);
        EXPECT_TRUE(log.empty());
    }
    EXPECT_EQ(log, (std::vector<FakeHandle>{5}));
}

TEST(VkUnique, MoveAssignmentDestroysTheOldHandleFirst)
{
    std::vector<FakeHandle> log;
    {
        Unique a(1, RecordingDeleter{&log});
        Unique b(2, RecordingDeleter{&log});
        b = std::move(a);
        EXPECT_EQ(log, (std::vector<FakeHandle>{2}));
        EXPECT_EQ(b.get(), 1u);
        EXPECT_FALSE(a);   // NOLINT(bugprone-use-after-move)
    }
    EXPECT_EQ(log, (std::vector<FakeHandle>{2, 1}));
}

TEST(VkUnique, SelfMoveAssignmentKeepsTheHandle)
{
    std::vector<FakeHandle> log;
    {
        Unique a(9, RecordingDeleter{&log});
        Unique& alias = a;
        a = std::move(alias);
        EXPECT_EQ(a.get(), 9u);
        EXPECT_TRUE(log.empty());
    }
    EXPECT_EQ(log, (std::vector<FakeHandle>{9}));
}

TEST(VkUnique, ReleaseGivesUpOwnershipWithoutDestroying)
{
    std::vector<FakeHandle> log;
    FakeHandle released = 0;
    {
        Unique u(4, RecordingDeleter{&log});
        released = u.release();
        EXPECT_FALSE(u);
    }
    EXPECT_EQ(released, 4u);
    EXPECT_TRUE(log.empty());
}

TEST(VkUnique, ResetWithANewHandleDestroysTheOldOne)
{
    std::vector<FakeHandle> log;
    {
        Unique u(10, RecordingDeleter{&log});
        u.reset(11, RecordingDeleter{&log});
        EXPECT_EQ(log, (std::vector<FakeHandle>{10}));
        EXPECT_EQ(u.get(), 11u);
    }
    EXPECT_EQ(log, (std::vector<FakeHandle>{10, 11}));
}

TEST(VkUnique, VectorGrowthMovesWithoutDoubleDestroy)
{
    std::vector<FakeHandle> log;
    {
        std::vector<Unique> v;
        for (FakeHandle h = 1; h <= 20; ++h)
            v.emplace_back(h, RecordingDeleter{&log});
        EXPECT_TRUE(log.empty());
    }
    ASSERT_EQ(log.size(), 20u);
    std::vector<FakeHandle> sorted = log;
    std::sort(sorted.begin(), sorted.end());
    for (FakeHandle h = 1; h <= 20; ++h)
        EXPECT_EQ(sorted[h - 1], h);
}

TEST(VkUnique, MakeDeviceUniqueCarriesTheDevice)
{
    const auto fakeDevice = reinterpret_cast<VkDevice>(static_cast<uintptr_t>(0x1234));
    UniquePipeline p = MakeDeviceUnique<&vkDestroyPipeline>(fakeDevice, VkPipeline{});
    EXPECT_FALSE(p);   // a null handle: the destructor must not call into the (fake) device
    EXPECT_EQ(p.deleter().device, fakeDevice);
}
