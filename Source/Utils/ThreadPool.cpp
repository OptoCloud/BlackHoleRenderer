#include "Utils/ThreadPool.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

namespace bhr {

namespace {
// True on pool workers and on a thread that is inside Run: a ParallelFor from there
// runs serially instead of waiting on the pool it is already part of.
thread_local bool t_inPool = false;
}

struct ThreadPool::Impl
{
    std::vector<std::thread> workers;
    std::mutex               submit;   // one loop on the pool at a time
    std::mutex               m;
    std::condition_variable  cvWork, cvDone;
    uint64_t                 gen     = 0;
    uint32_t                 pending = 0;
    bool                     stop    = false;

    // The current loop.
    size_t              count = 0, grain = 1;
    void*               ctx   = nullptr;
    RangeFn             fn    = nullptr;
    std::atomic<size_t> next{0};

    void Work()
    {
        for (;;)
        {
            const size_t b = next.fetch_add(grain, std::memory_order_relaxed);
            if (b >= count) return;
            fn(ctx, b, std::min(b + grain, count));
        }
    }

    void WorkerLoop()
    {
        t_inPool = true;
        uint64_t seen = 0;
        for (;;)
        {
            {
                std::unique_lock lk(m);
                cvWork.wait(lk, [&] { return stop || gen != seen; });
                if (stop) return;
                seen = gen;
            }
            Work();
            {
                std::lock_guard lk(m);
                if (--pending == 0) cvDone.notify_one();
            }
        }
    }
};

ThreadPool& ThreadPool::Get()
{
    // Never destroyed: joining workers from a static destructor at exit is fragile on
    // Windows, and the OS reclaims the threads with the process.
    static ThreadPool* pool = new ThreadPool();
    return *pool;
}

ThreadPool::ThreadPool() : m_impl(new Impl)
{
    const uint32_t hw = std::clamp(std::thread::hardware_concurrency(), 1u, 64u);
    m_impl->workers.reserve(hw - 1);
    for (uint32_t t = 1; t < hw; ++t)
        m_impl->workers.emplace_back([this] { m_impl->WorkerLoop(); });
}

ThreadPool::~ThreadPool()
{
    {
        std::lock_guard lk(m_impl->m);
        m_impl->stop = true;
    }
    m_impl->cvWork.notify_all();
    for (auto& th : m_impl->workers) th.join();
    delete m_impl;
}

uint32_t ThreadPool::ThreadCount() const
{
    return static_cast<uint32_t>(m_impl->workers.size()) + 1;
}

void ThreadPool::Run(size_t count, size_t grain, void* ctx, RangeFn fn)
{
    if (count == 0) return;
    Impl& im = *m_impl;
    if (grain == 0) grain = std::max<size_t>(1, count / (size_t(ThreadCount()) * 8));
    if (t_inPool || im.workers.empty() || count <= grain)
    {
        fn(ctx, 0, count);
        return;
    }

    std::lock_guard submitLock(im.submit);
    t_inPool = true;
    {
        std::lock_guard lk(im.m);
        im.count   = count;
        im.grain   = grain;
        im.ctx     = ctx;
        im.fn      = fn;
        im.next.store(0, std::memory_order_relaxed);
        im.pending = static_cast<uint32_t>(im.workers.size());
        ++im.gen;
    }
    im.cvWork.notify_all();
    im.Work();
    {
        std::unique_lock lk(im.m);
        im.cvDone.wait(lk, [&] { return im.pending == 0; });
    }
    t_inPool = false;
}

} // namespace bhr
