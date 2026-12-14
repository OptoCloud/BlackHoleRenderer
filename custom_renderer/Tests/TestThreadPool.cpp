#include <gtest/gtest.h>

#include "Utils/ThreadPool.h"

#include <atomic>
#include <thread>
#include <vector>

using bhr::ParallelFor;
using bhr::ParallelForRange;

TEST(ThreadPool, EveryIndexExactlyOnce)
{
    for (size_t n : {size_t(0), size_t(1), size_t(7), size_t(1000), size_t(1'000'003)})
    {
        std::vector<std::atomic<int>> hits(n);
        ParallelFor(n, [&](size_t i) { hits[i].fetch_add(1, std::memory_order_relaxed); });
        for (size_t i = 0; i < n; ++i) ASSERT_EQ(hits[i].load(), 1) << "n=" << n << " i=" << i;
    }
}

TEST(ThreadPool, RangesAreDisjointAndCover)
{
    const size_t n = 100'000;
    std::vector<int> hits(n, 0);
    ParallelForRange(n, [&](size_t b, size_t e)
    {
        ASSERT_LT(b, e);
        for (size_t i = b; i < e; ++i) ++hits[i];
    }, 333);
    for (size_t i = 0; i < n; ++i) ASSERT_EQ(hits[i], 1);
}

TEST(ThreadPool, NestedCallsRunSerially)
{
    const size_t n = 64, m = 500;
    std::vector<std::atomic<int>> hits(n * m);
    ParallelFor(n, [&](size_t i)
    {
        ParallelFor(m, [&](size_t j) { hits[i * m + j].fetch_add(1); });
    }, 1);
    for (auto& h : hits) ASSERT_EQ(h.load(), 1);
}

TEST(ThreadPool, ConcurrentCallersBothComplete)
{
    const size_t n = 200'000;
    std::vector<std::atomic<int>> a(n), b(n);
    std::thread other([&] { for (int r = 0; r < 20; ++r) ParallelFor(n, [&](size_t i) { a[i].fetch_add(1); }); });
    for (int r = 0; r < 20; ++r) ParallelFor(n, [&](size_t i) { b[i].fetch_add(1); });
    other.join();
    for (size_t i = 0; i < n; ++i) { ASSERT_EQ(a[i].load(), 20); ASSERT_EQ(b[i].load(), 20); }
}
