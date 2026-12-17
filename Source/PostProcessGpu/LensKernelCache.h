#pragma once

// PostProcessGpu/LensKernelCache.h - the lens-PSF bloom's kernel spectra on the GPU, one per
// bloom level size. Building one costs the CPU a good part of a second on a headset-sized eye,
// so a caller that knows its sizes (VR: the resolution levels) asks for all of them ahead and
// shares the cache between its chains. In the background mode the build and the staging copy
// run on a worker thread and the frame only records a buffer copy; a chain keeps using the last
// kernel of a size while the next one is built. Without it a kernel is built where it is asked
// for (desktop, headless: the frame has the kernel its settings describe).

#include "PostProcessGpu/GpuPostContext.h"
#include "PostProcessCore/LensFlareModel.h"
#include "PostProcessCore/PostSettings.h"
#include "Renderer/Buffer.h"

#include <cstddef>
#include <cstdint>
#include <future>
#include <vector>

namespace bhr {

class LensKernelCache
{
public:
    struct Kernel
    {
        VkBuffer buffer = VK_NULL_HANDLE;   // nx * ny complex floats per channel, three channels
        uint32_t nx = 0, ny = 0;
        uint64_t id = 0;                    // changes when `buffer` does (descriptor set key)
    };

    // `slots`: how many level sizes are kept (the least recently asked for goes first).
    LensKernelCache(const GpuPostContext& ctx, size_t slots, bool background);
    // The GPU must be done with every frame that used a kernel. Waits for a running build.
    ~LensKernelCache();
    LensKernelCache(const LensKernelCache&) = delete;
    LensKernelCache& operator=(const LensKernelCache&) = delete;

    // Once per recorded frame, before the chains that share the cache: takes a finished build
    // (records its copy into `cmd`), starts the next one, releases what old frames held.
    void Poll(VkCommandBuffer cmd);

    // The level mipW x mipH under `s` will be wanted: built at the next Poll if it is not.
    void Prepare(const post::PostProcessSettings& s, int mipW, int mipH);

    // The kernel to convolve a mipW x mipH level with. In the background mode the newest one
    // built for that size (it may lag a settings change by the build), null before the first;
    // otherwise built now (the copy recorded into `cmd`).
    [[nodiscard]] const Kernel* Get(VkCommandBuffer cmd, const post::PostProcessSettings& s, int mipW, int mipH);

    // Complex cells per channel of the largest grid asked for (to size FFT work buffers).
    [[nodiscard]] size_t MaxCells() const;

private:
    struct Slot
    {
        int      mipW = 0, mipH = 0;            // 0 = free
        uint64_t lastUse = 0;
        post::PostProcessSettings wanted;       // what the next build is made from
        uint64_t wantedHash = 0, builtHash = 0; // builtHash 0 = no kernel yet
        uint32_t nx = 0, ny = 0;                // grid of the wanted kernel
        Buffer   buffer;
        Kernel   kernel;
    };
    struct Result
    {
        size_t   slot = 0;
        int      mipW = 0, mipH = 0;
        uint64_t hash = 0;
        uint32_t nx = 0, ny = 0;
        Buffer   staging;                       // the three spectra, host visible
    };
    struct Retired
    {
        Buffer   buffer;
        uint64_t tick = 0;
    };

    Slot&  SlotFor(int mipW, int mipH);
    Result Build(size_t slot, const post::PostProcessSettings& s, int mipW, int mipH, uint32_t nx, uint32_t ny,
                 uint64_t hash, bool parallel);
    void   Take(VkCommandBuffer cmd, Result result);

    GpuPostContext          m_ctx;
    bool                    m_background = false;
    std::vector<Slot>       m_slots;
    std::vector<Retired>    m_retired;          // freed a few Polls after their last use
    std::future<Result>     m_job;              // one build at a time (it owns m_model)
    post::LensFlareModel    m_model;
    uint64_t                m_tick = 0, m_use = 0, m_nextId = 0;
};

} // namespace bhr
