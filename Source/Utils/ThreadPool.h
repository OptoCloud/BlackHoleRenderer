#pragma once
// One persistent worker pool for the CPU-side parallel loops (post-process, particles,
// sky tools). Spawning hardware_concurrency threads per loop cost ~ten create/join
// rounds per post-process Apply; these workers live for the whole process instead.
//
// ParallelFor hands out contiguous index blocks from an atomic counter: contiguous
// blocks keep each thread on its own cache lines, and the dynamic hand-out balances
// loops whose per-index cost varies (flare pixels, rows near the hole).
// A ParallelFor issued from inside a pool worker, or while another thread's loop is
// running, still completes: nested calls run serially on the calling thread.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <type_traits>
#include <utility>

namespace bhr {

class ThreadPool
{
public:
    // Calls fn(begin, end) on disjoint blocks covering [0, count).
    using RangeFn = void (*)(void* ctx, size_t begin, size_t end);

    static ThreadPool& Get();

    uint32_t ThreadCount() const;   // workers + the calling thread

    // grain = indices per block; 0 picks about 8 blocks per thread.
    void Run(size_t count, size_t grain, void* ctx, RangeFn fn);

    ~ThreadPool();
    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

private:
    ThreadPool();
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

// fn(i) for every i in [0, count), spread over the pool.
template<class Fn>
void ParallelFor(size_t count, Fn&& fn, size_t grain = 0)
{
    if (count == 0) return;
    auto call = [](void* ctx, size_t b, size_t e)
    {
        auto& f = *static_cast<std::remove_reference_t<Fn>*>(ctx);
        for (size_t i = b; i < e; ++i) f(i);
    };
    ThreadPool::Get().Run(count, grain, const_cast<void*>(static_cast<const void*>(&fn)), call);
}

// fn(begin, end) per block, for loops that want to hoist per-block work.
template<class Fn>
void ParallelForRange(size_t count, Fn&& fn, size_t grain = 0)
{
    if (count == 0) return;
    auto call = [](void* ctx, size_t b, size_t e)
    {
        (*static_cast<std::remove_reference_t<Fn>*>(ctx))(b, e);
    };
    ThreadPool::Get().Run(count, grain, const_cast<void*>(static_cast<const void*>(&fn)), call);
}

} // namespace bhr
