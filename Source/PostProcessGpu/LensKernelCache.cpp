// The lens kernel spectra on the GPU (PostProcessGpu/LensKernelCache.h).

#include "PostProcessGpu/LensKernelCache.h"

#include "PostProcessCore/LensBloom.h"
#include "Renderer/VkHelpers.h"
#include "Utils/Log.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <utility>

namespace bhr::post {
#include "Post/PostGpu.hlsli"
}

namespace bhr {

using namespace post;

namespace {

// Frames a replaced buffer is kept: more than the frames in flight.
constexpr uint64_t kRetireAfter = 4;

} // namespace

LensKernelCache::LensKernelCache(const GpuPostContext& ctx, size_t slots, bool background)
    : m_ctx(ctx), m_background(background), m_slots(std::max<size_t>(slots, 1))
{
}

LensKernelCache::~LensKernelCache()
{
    if (m_job.valid())
        m_job.get().staging.Destroy(m_ctx.allocator);
    for (Slot& s : m_slots) s.buffer.Destroy(m_ctx.allocator);
    for (Retired& r : m_retired) r.buffer.Destroy(m_ctx.allocator);
}

LensKernelCache::Slot& LensKernelCache::SlotFor(int mipW, int mipH)
{
    for (Slot& s : m_slots)
        if (s.mipW == mipW && s.mipH == mipH)
            return s;
    Slot& s = *std::ranges::min_element(m_slots, {}, &Slot::lastUse);
    s.mipW = mipW;
    s.mipH = mipH;
    s.wantedHash = s.builtHash = 0;    // the buffer stays, its contents are of another size
    s.kernel = {};
    return s;
}

void LensKernelCache::Prepare(const PostProcessSettings& s, int mipW, int mipH)
{
    if (mipW <= 0 || mipH <= 0)
        return;
    const LensBloomGrid grid = LensBloomGridSize(s, mipW, mipH);
    if (grid.nx > kPostFftMaxN || grid.ny > kPostFftMaxN)
        return;                         // the chain draws the pyramid bloom then
    Slot& slot = SlotFor(mipW, mipH);
    slot.lastUse = ++m_use;
    const uint64_t hash = LensKernelHash(s, grid.nx, grid.ny, mipH);
    if (hash == slot.wantedHash)
        return;
    slot.wanted     = s;
    slot.wantedHash = hash;
    slot.nx         = static_cast<uint32_t>(grid.nx);
    slot.ny         = static_cast<uint32_t>(grid.ny);
}

LensKernelCache::Result LensKernelCache::Build(size_t slot, const PostProcessSettings& s, int mipW, int mipH,
                                               uint32_t nx, uint32_t ny, uint64_t hash, bool parallel)
{
    const auto start = std::chrono::steady_clock::now();
    std::array<std::vector<Cplx>, 3> spectra;
    BuildLensKernel(s, nx, ny, mipH, m_model, spectra, parallel);

    Result r{.slot = slot, .mipW = mipW, .mipH = mipH, .hash = hash, .nx = nx, .ny = ny, .staging = {}};
    const size_t channel = static_cast<size_t>(nx) * ny * sizeof(Cplx);
    r.staging.Create(m_ctx.allocator, channel * 3, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_MEMORY_USAGE_CPU_ONLY);
    auto* dst = static_cast<uint8_t*>(r.staging.Map(m_ctx.allocator));
    for (size_t c = 0; c < 3; ++c)
        std::memcpy(dst + c * channel, spectra[c].data(), channel);
    r.staging.Flush(m_ctx.allocator);
    r.staging.Unmap(m_ctx.allocator);
    LOG_INFO("Post FX: lens kernel {}x{} for a {}x{} level built in {:.0f} ms", nx, ny, mipW, mipH,
             std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    return r;
}

void LensKernelCache::Take(VkCommandBuffer cmd, Result result)
{
    Slot& slot = m_slots[result.slot];
    if (slot.mipW != result.mipW || slot.mipH != result.mipH)
    {
        result.staging.Destroy(m_ctx.allocator);      // the slot went to another size meanwhile
        return;
    }
    const VkDeviceSize bytes = result.staging.GetSize();
    if (slot.buffer.GetSize() < bytes || slot.buffer.GetBuffer() == VK_NULL_HANDLE)
    {
        if (slot.buffer.GetBuffer() != VK_NULL_HANDLE)
            m_retired.push_back({std::move(slot.buffer), m_tick});
        slot.buffer.Create(m_ctx.allocator, bytes,
                           VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                           VMA_MEMORY_USAGE_GPU_ONLY);
        slot.kernel.id = ++m_nextId;
    }
    else if (slot.kernel.id == 0)
        slot.kernel.id = ++m_nextId;

    // After earlier frames' reads of the buffer, before this frame's.
    CmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT,
                     VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    const VkBufferCopy region{0, 0, bytes};
    vkCmdCopyBuffer(cmd, result.staging.GetBuffer(), slot.buffer.GetBuffer(), 1, &region);
    CmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT);

    slot.kernel.buffer = slot.buffer.GetBuffer();
    slot.kernel.nx     = result.nx;
    slot.kernel.ny     = result.ny;
    slot.builtHash     = result.hash;
    m_retired.push_back({std::move(result.staging), m_tick});
}

void LensKernelCache::Poll(VkCommandBuffer cmd)
{
    ++m_tick;
    std::erase_if(m_retired, [&](Retired& r) {
        if (m_tick - r.tick < kRetireAfter)
            return false;
        r.buffer.Destroy(m_ctx.allocator);
        return true;
    });
    if (!m_background)
        return;
    if (m_job.valid())
    {
        if (m_job.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        Take(cmd, m_job.get());
    }
    // The most recently asked for of the stale ones first (the level in use).
    Slot* next = nullptr;
    for (Slot& s : m_slots)
        if (s.mipW != 0 && s.wantedHash != s.builtHash && (next == nullptr || s.lastUse > next->lastUse))
            next = &s;
    if (next != nullptr)
        m_job = std::async(std::launch::async,
                           [this, i = static_cast<size_t>(next - m_slots.data()), s = next->wanted, w = next->mipW,
                            h = next->mipH, nx = next->nx, ny = next->ny, hash = next->wantedHash] {
                               return Build(i, s, w, h, nx, ny, hash, /*parallel=*/false);
                           });
}

const LensKernelCache::Kernel* LensKernelCache::Get(VkCommandBuffer cmd, const PostProcessSettings& s, int mipW, int mipH)
{
    Prepare(s, mipW, mipH);
    Slot& slot = SlotFor(mipW, mipH);
    if (!m_background && slot.wantedHash != slot.builtHash)
        Take(cmd, Build(static_cast<size_t>(&slot - m_slots.data()), slot.wanted, mipW, mipH, slot.nx, slot.ny,
                        slot.wantedHash, /*parallel=*/true));
    return slot.builtHash != 0 ? &slot.kernel : nullptr;
}

size_t LensKernelCache::MaxCells() const
{
    size_t cells = 0;
    for (const Slot& s : m_slots)
        cells = std::max({cells, static_cast<size_t>(s.nx) * s.ny, static_cast<size_t>(s.kernel.nx) * s.kernel.ny});
    return cells;
}

} // namespace bhr
