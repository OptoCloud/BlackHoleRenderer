#pragma once

#include <algorithm>
#include <utility>
#include <atomic>
#include <condition_variable>
#include <cmath>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

namespace bhr::universe::detail {

struct TileKey
{
    int level, x, y;
    TileKey Parent() const { return {level-1,x/2,y/2}; }
    size_t Index() const { return ((size_t(2) << (2*level))-2)/3 + y*(2 << level)+x; }
};

// Only the owner publishes or evicts tiles, between frames. Sample threads
// see one immutable hierarchy. Workers only touch their own unpublished data
// and a parent that stays pinned until its final child has been released.
template<class Data>
class TerrainStream
{
    struct Slot
    {
        std::unique_ptr<Data> data;
        std::atomic<uint64_t> touched{0};
        std::atomic<uint64_t> requested{0};
        uint64_t published = 0;
        int children = 0;
        bool pinned = false;
    };
    struct Job { TileKey key; std::unique_ptr<Data> data; };
    using Loader = std::function<void(TileKey,Data&,const Data*)>;
    Loader load;
    const size_t budget;
    static constexpr size_t maxJobs = 32;
    std::vector<Slot> slots;
    std::vector<TileKey> resident;
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<TileKey> queue;
    std::deque<Job> completed;
    std::exception_ptr failure;
    uint64_t frame = 1;
    size_t pending = 0;
    std::atomic<bool> full{false};
    bool stopping = false;
    std::vector<std::jthread> workers;

    void Run()
    {
        try
        {
            for (;;)
            {
                std::unique_lock lock(mutex);
                wake.wait(lock,[&]{ return stopping || !queue.empty(); });
                if (stopping) return;
                const auto key = queue.front();
                queue.pop_front();
                lock.unlock();
                auto data = std::make_unique<Data>();
                load(key,*data,slots[key.Parent().Index()].data.get());
                lock.lock();
                completed.push_back({key,std::move(data)});
            }
        }
        catch (...)
        {
            std::lock_guard lock(mutex);
            failure = std::current_exception();
            stopping = true;
            wake.notify_all();
        }
    }

    void Request(TileKey key)
    {
        if (full.load(std::memory_order_relaxed)) return;
        auto& slot = slots[key.Index()];
        if (slot.requested.load(std::memory_order_relaxed)) return;
        uint64_t idle = 0;
        if (!slot.requested.compare_exchange_strong(idle,frame)) return;
        std::lock_guard lock(mutex);
        if (pending>=maxJobs || resident.size()+pending>=budget)
        {
            slot.requested=0;
            full=true;
            return;
        }
        queue.push_back(key);
        ++slots[key.Parent().Index()].children;
        ++pending;
        wake.notify_one();
    }

public:
    TerrainStream(size_t limit,Loader loader)
        : load(std::move(loader)), budget(limit), slots(TileKey{9,0,0}.Index())
    {
        if (budget<64 || budget>slots.size()) throw std::invalid_argument("Invalid streaming budget");
        resident.reserve(budget);
    }

    ~TerrainStream()
    {
        {
            std::lock_guard lock(mutex);
            stopping = true;
        }
        wake.notify_all();
        // jthread objects are destroyed first and join before slot storage.
    }

    void Pin(TileKey key,std::unique_ptr<Data>& data)
    {
        auto& slot=slots[key.Index()];
        if (slot.data) return;
        if (!data || resident.size()>=budget) throw std::runtime_error("Invalid terrain pin");
        slot.data=std::move(data);
        slot.pinned=true;
        resident.push_back(key);
    }

    void Advance()
    {
        std::lock_guard lock(mutex);
        if (failure) std::rethrow_exception(failure);
        if (workers.empty())
            for (int i=0;i<2;++i) workers.emplace_back([this]{ Run(); });
        for (auto& job : completed)
        {
            auto& slot=slots[job.key.Index()];
            slot.data=std::move(job.data);
            slot.published=frame+1;
            slot.touched=frame;
            slot.requested=0;
            resident.push_back(job.key);
            --pending;
        }
        completed.clear();
        // Drop queued work that has fallen out of the visible footprint.
        std::erase_if(queue,[&](TileKey key){
            auto& slot=slots[key.Index()];
            if (slot.touched.load()==frame) return false;
            --slots[key.Parent().Index()].children;
            slot.requested=0;
            --pending;
            return true;
        });
        // Only reclaim unused leaves. Under pressure a visible parent is
        // preferable to repeatedly replacing visible siblings each frame.
        if (resident.size()+pending > budget*3/4) std::erase_if(resident,[&](TileKey key){
            auto& slot=slots[key.Index()];
            if (slot.pinned || slot.children || slot.touched.load()==frame) return false;
            slot.data.reset();
            --slots[key.Parent().Index()].children;
            return true;
        });
        ++frame;
        full=false;
    }

    const Data& Find(TileKey& key)
    {
        auto missing=key;
        while (!slots[key.Index()].data)
        {
            if (!key.level) throw std::logic_error("Missing terrain root");
            missing=key;
            key=key.Parent();
        }
        auto& slot=slots[key.Index()];
        if (slot.touched.load(std::memory_order_relaxed)!=frame)
            slot.touched.store(frame,std::memory_order_relaxed);
        if (missing.level!=key.level)
        {
            auto& target=slots[missing.Index()];
            if (target.touched.load(std::memory_order_relaxed)!=frame)
                target.touched.store(frame,std::memory_order_relaxed);
            Request(missing);
        }
        return *slot.data;
    }

    // Smooth the last few grid cells into the common parent at exposed
    // edges. Include the diagonal so all four tiles agree at a corner.
    float DetailWeight(TileKey key, double x, double y, int cells) const
    {
        if (key.level<=1) return 1;
        constexpr double width = 4;
        const double dx = std::min(x,cells-x), dy = std::min(y,cells-y);
        // Both sides of a shared edge must use the younger tile's age.
        // A missing neighbour has zero weight. Pinned tiles start mature.
        auto maturity = [&](TileKey k) {
            const auto& slot = slots[k.Index()];
            if (!slot.data) return 0.;
            if (slot.pinned) return 1.;
            return std::min(1.,double(frame-slot.published)/4.);
        };
        double weight = maturity(key);
        if (dx<width || dy<width)
        {
            const int columns = 2<<key.level;
            const int nx = (key.x+(x<cells/2 ? -1 : 1)+columns)%columns;
            const int ny = key.y+(y<cells/2 ? -1 : 1);
            auto limit = [&](int u,int v,double distance) {
                if (v<0 || v>=columns/2 || distance>=width) return;
                const double neighbour = maturity({key.level,u,v});
                weight = std::min(weight,std::lerp(neighbour,1.,std::max(0.,distance/width)));
            };
            limit(nx,key.y,dx);
            limit(key.x,ny,dy);
            limit(nx,ny,std::max(dx,dy));
        }
        return float(weight*weight*(3-2*weight));
    }

    size_t Resident() const { return resident.size(); }
    size_t Pending() const { return pending; }
};

} // namespace bhr::universe::detail
