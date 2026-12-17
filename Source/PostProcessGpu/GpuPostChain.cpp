#include "PostProcessGpu/GpuPostChain.h"

#include "PostProcessCore/LensBloom.h"
#include "PostProcessCore/Vhs.h"
#include "Renderer/DescriptorAllocator.h"
#include "Renderer/PipelineCache.h"
#include "Renderer/SpirvReflect.h"
#include "Renderer/VkHelpers.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <stdexcept>

namespace bhr::post {
// The per-frame block and the binding table, typed once for C++ and HLSL.
#include "Post/PostGpu.hlsli"
}

namespace bhr {

using namespace post;

namespace {

constexpr VkFormat kFormat = VK_FORMAT_R16G16B16A16_SFLOAT;

// Byte layout of the uploaded structs: the DX structured-buffer layout DXC gives them
// (checked against the SPIR-V offsets when this was written; a mismatch would read
// garbage on the GPU, so any change to these structs must keep the asserts true). The
// array stride must also be a multiple of the struct's Vulkan alignment (8 with a float2,
// 16 with a float3) and every float2 8-aligned, or the module breaks the storage-buffer
// layout rules (VUID-VkShaderModuleCreateInfo-pCode-08737; spirv-val reports it).
static_assert(sizeof(PostFrameGpu) == 1344 && sizeof(PostFrameGpu) % 8 == 0, "PostFrameGpu layout (Post/PostGpu.hlsli)");
static_assert(offsetof(PostFrameGpu, o) == 216 && offsetof(PostFrameGpu, o.axis) % 8 == 0
              && offsetof(PostFrameGpu, cf) == 296 && offsetof(PostFrameGpu, lf) == 880
              && offsetof(PostFrameGpu, w) == 1264, "PostFrameGpu member offsets");
static_assert(sizeof(FlareEmitter) == 32 && offsetof(FlareEmitter, uv) == 16, "FlareEmitter stride 32, uv 8-aligned");
static_assert(sizeof(FlareGhost) == 48 && offsetof(FlareGhost, tint) == 0, "FlareGhost stride 48, tint first");
static_assert(kCrackBinsGpu == kCrackBins, "crack bins (Post/PostGpu.hlsli vs LensCrack.h)");

// What the live chain runs (PlanFrame approximates the rest, LastApproximations): no HDR
// scan for auto sources, no whole-image ghosts, no crack-face scatter; grain and the
// Classic failure inside the composite pass; FFT lines up to kPostFftMaxN.
constexpr PostCaps kGpuCaps{.autoSources = false, .imageGhosts = false, .crackScatter = false,
                            .fuseComposite = true, .maxFftN = static_cast<uint32_t>(kPostFftMaxN)};

// Must match PostPush in Post/PostGpu.hlsli.
struct Push
{
    int32_t  srcW = 0, srcH = 0, dstW = 0, dstH = 0;
    uint32_t n = 0, logN = 0, elemStride = 0, lineStride = 0, chanStride = 0;
    int32_t  sign = 0;
    uint32_t pad0 = 0, pad1 = 0;
};

constexpr std::array kPassFile = {
    "PostOptics", "PostSmear", "PostHits", "PostBloomBright", "PostBloomDown", "PostBloomUp",
    "PostLensLoad", "PostFft", "PostFftMul", "PostLensStore", "PostFlare", "PostComposite", "PostLink",
    "PostVhs",
};
static_assert(kPassFile.size() == 14, "one shader per pass");

uint32_t Groups(uint32_t n, uint32_t g) { return (n + g - 1u) / g; }

uint32_t Log2(uint32_t n)
{
    uint32_t l = 0;
    while ((1u << l) < n) ++l;
    return l;
}

// A buffer update recorded in the command buffer (vkCmdUpdateBuffer, 64 KB at a time),
// ordered after every earlier read of the buffer and before the compute passes after it.
void CmdUpload(VkCommandBuffer cmd, VkBuffer buffer, const void* data, size_t bytes)
{
    if (bytes == 0) return;
    CmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_READ_BIT,
                     VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t off = 0; off < bytes; off += 65536)
    {
        const size_t n = std::min<size_t>(65536, bytes - off);
        vkCmdUpdateBuffer(cmd, buffer, off, (n + 3) & ~size_t(3), p + off);
    }
    CmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT);
}

} // namespace

void GpuPostChain::Init(const GpuPostContext& ctx, VkExtent2D maxExtent, VkImageView input)
{
    if (m_ready) Shutdown();
    m_ctx   = ctx;
    m_max   = maxExtent;
    m_input = input;
    VkDevice dev = ctx.device;
    VmaAllocator al = ctx.allocator;

    for (size_t i = 0; i < m_pass.size(); ++i)
    {
        const std::string path = ctx.shaderDir + "/Post/" + kPassFile[i] + ".spv";
        m_pass[i].cp.Create(dev, ctx.cache, path.c_str(), 1);
        const ReflectedShader r = ReflectSpirvFile(path);
        m_pass[i].bindings = r.setBindings.empty() ? std::vector<VkDescriptorSetLayoutBinding>{} : r.setBindings[0];
    }

    const VkImageUsageFlags usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    for (Image* img : {&m_optics, &m_hits, &m_smear, &m_tmp, &m_out})
        img->Create(al, dev, maxExtent.width, maxExtent.height, kFormat, usage);
    for (int i = 0; i < kBloomLevels; ++i)
        m_bloom[i].Create(al, dev, BloomMipDim(maxExtent.width, i), BloomMipDim(maxExtent.height, i), kFormat, usage);
    m_flare.Create(al, dev, BloomMipDim(maxExtent.width, 0), BloomMipDim(maxExtent.height, 0), kFormat, usage);
    m_psf.Create(al, dev, kFlarePsfDim, kFlarePsfDim, kFormat, usage | VK_IMAGE_USAGE_TRANSFER_DST_BIT);

    const VkBufferUsageFlags bu = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    m_frame.Create(al, sizeof(PostFrameGpu), bu, VMA_MEMORY_USAGE_GPU_ONLY);
    m_emitters.Create(al, sizeof(FlareEmitter) * kMaxFlareEmitters, bu, VMA_MEMORY_USAGE_GPU_ONLY);
    m_ghosts.Create(al, sizeof(FlareGhost) * kMaxFlareGhosts, bu, VMA_MEMORY_USAGE_GPU_ONLY);
    m_twiddle.Create(al, sizeof(float) * 2 * (kPostFftMaxN / 2), bu, VMA_MEMORY_USAGE_GPU_ONLY);
    m_vhsFrame.Create(al, sizeof(VhsFrame), bu, VMA_MEMORY_USAGE_GPU_ONLY);
    for (GrowBuffer* b : {&m_crackW, &m_crackS, &m_crackShift, &m_fft, &m_scratch, &m_vhsWork})
        Grow(*b, 256, bu);
    if (m_shared == nullptr)
    {
        m_ownKernels = std::make_unique<LensKernelCache>(ctx, 1, /*background=*/false);
    }

    // Twiddles from double-precision angles, like Fft1D's per-stage roots.
    std::vector<float> tw(kPostFftMaxN);
    for (int j = 0; j < kPostFftMaxN / 2; ++j)
    {
        const double a = -6.283185307179586 * j / kPostFftMaxN;
        tw[2 * j]     = static_cast<float>(std::cos(a));
        tw[2 * j + 1] = static_cast<float>(std::sin(a));
    }
    UploadOneShot(m_twiddle.GetBuffer(), tw.data(), tw.size() * sizeof(float));

    // Every image lives in GENERAL.
    OneShot shot = BeginOneShot(dev, ctx.queue, ctx.queueFamily);
    std::vector<Image*> all = {&m_optics, &m_hits, &m_smear, &m_tmp, &m_out, &m_flare, &m_psf};
    for (Image& b : m_bloom) all.push_back(&b);
    for (Image* img : all)
        CmdImageBarrier(shot.cmd, img->GetImage(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                        VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                        VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    if (!EndOneShot(shot))
        throw std::runtime_error("GpuPostChain: image setup failed");

    m_emitterScratch.assign(kMaxFlareEmitters, FlareEmitter{});
    m_psfValid = false;
    m_psfUploaded = 0;
    m_kernel = {};
    m_crackKey = 0;
    m_crackField = {};
    m_ready = true;
}

void GpuPostChain::Shutdown()
{
    if (m_ctx.device == VK_NULL_HANDLE) return;
    VkDevice dev = m_ctx.device;
    VmaAllocator al = m_ctx.allocator;
    for (PassData& p : m_pass) { p.cp.Destroy(dev); p.bindings.clear(); }
    m_sets.clear();   // the sets go back with the allocator's pools
    for (Image* img : {&m_optics, &m_hits, &m_smear, &m_tmp, &m_out, &m_flare, &m_psf})
        img->Destroy(al, dev);
    for (Image& b : m_bloom) b.Destroy(al, dev);
    for (Buffer* b : {&m_frame, &m_emitters, &m_ghosts, &m_twiddle, &m_vhsFrame})
        b->Destroy(al);
    for (GrowBuffer* b : {&m_crackW, &m_crackS, &m_crackShift, &m_fft, &m_scratch, &m_vhsWork})
    {
        b->buf.Destroy(al);
        b->capacity = 0;
    }
    m_ownKernels.reset();
    m_ready = false;
    m_ctx = {};
}

bool GpuPostChain::Grow(GrowBuffer& b, VkDeviceSize bytes, VkBufferUsageFlags usage)
{
    if (bytes <= b.capacity) return false;
    if (b.capacity > 0)
    {
        vkDeviceWaitIdle(m_ctx.device);    // in-flight frames may still read the old one
        b.buf.Destroy(m_ctx.allocator);
    }
    b.capacity = std::max(bytes, b.capacity + b.capacity / 4);
    b.buf.Create(m_ctx.allocator, b.capacity, usage, VMA_MEMORY_USAGE_GPU_ONLY);
    m_sets.clear();                        // they point at the old buffer
    return true;
}

void GpuPostChain::UploadOneShot(VkBuffer dst, const void* data, VkDeviceSize bytes)
{
    Buffer staging;
    staging.Create(m_ctx.allocator, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_MEMORY_USAGE_CPU_ONLY);
    std::memcpy(staging.Map(m_ctx.allocator), data, bytes);
    staging.Flush(m_ctx.allocator);
    staging.Unmap(m_ctx.allocator);

    OneShot shot = BeginOneShot(m_ctx.device, m_ctx.queue, m_ctx.queueFamily);
    // After everything submitted earlier (frames in flight may read `dst`).
    CmdMemoryBarrier(shot.cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    const VkBufferCopy region{0, 0, bytes};
    vkCmdCopyBuffer(shot.cmd, staging.GetBuffer(), dst, 1, &region);
    CmdMemoryBarrier(shot.cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT);
    const bool ok = EndOneShot(shot);
    staging.Destroy(m_ctx.allocator);
    if (!ok) throw std::runtime_error("GpuPostChain: upload failed");
}

void GpuPostChain::UploadPsf(const LensFlareModel& model)
{
    const VkDeviceSize bytes = model.psf.size() * sizeof(Half4);
    Buffer staging;
    staging.Create(m_ctx.allocator, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_MEMORY_USAGE_CPU_ONLY);
    std::memcpy(staging.Map(m_ctx.allocator), model.psf.data(), bytes);
    staging.Flush(m_ctx.allocator);
    staging.Unmap(m_ctx.allocator);

    OneShot shot = BeginOneShot(m_ctx.device, m_ctx.queue, m_ctx.queueFamily);
    CmdMemoryBarrier(shot.cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkBufferImageCopy r{};
    r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    r.imageExtent      = {static_cast<uint32_t>(model.psfDim), static_cast<uint32_t>(model.psfDim), 1};
    vkCmdCopyBufferToImage(shot.cmd, staging.GetBuffer(), m_psf.GetImage(), VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    CmdMemoryBarrier(shot.cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT);
    const bool ok = EndOneShot(shot);
    staging.Destroy(m_ctx.allocator);
    if (!ok) throw std::runtime_error("GpuPostChain: PSF upload failed");
    m_psfUploaded = model.hash;
    m_psfValid = true;
}

VkDescriptorSet GpuPostChain::Set(Pass pass, VkImageView src, VkImageView dst)
{
    const auto key = std::make_tuple(static_cast<int>(pass), src, dst, pass == Pass::kFftMul ? m_kernel.id : 0);
    if (auto it = m_sets.find(key); it != m_sets.end())
        return it->second;

    const PassData& pd = m_pass[static_cast<size_t>(pass)];
    VkDescriptorSet set = m_ctx.descriptors->Allocate(m_ctx.device, pd.cp.SetLayout(0));

    std::vector<VkDescriptorImageInfo>  imgs;
    std::vector<VkDescriptorBufferInfo> bufs;
    imgs.reserve(pd.bindings.size());
    bufs.reserve(pd.bindings.size());
    std::vector<VkWriteDescriptorSet> writes;
    for (const VkDescriptorSetLayoutBinding& b : pd.bindings)
    {
        VkImageView view = VK_NULL_HANDLE;
        VkBuffer    buf  = VK_NULL_HANDLE;
        switch (b.binding)
        {
            case 0:  view = src; break;
            case 1:  view = dst; break;
            case 2:  view = m_input; break;
            case 3:  view = m_bloom[0].GetView(); break;
            case 4:  view = m_flare.GetView(); break;
            case 5:  view = m_smear.GetView(); break;
            case 6:  view = m_psf.GetView(); break;
            case 7:  buf = m_frame.GetBuffer(); break;
            case 8:  buf = m_emitters.GetBuffer(); break;
            case 9:  buf = m_ghosts.GetBuffer(); break;
            case 10: buf = m_crackW.buf.GetBuffer(); break;
            case 11: buf = m_crackS.buf.GetBuffer(); break;
            case 12: buf = m_crackShift.buf.GetBuffer(); break;
            case 13: buf = m_fft.buf.GetBuffer(); break;
            case 15: buf = m_kernel.buffer; break;
            case 16: buf = m_twiddle.GetBuffer(); break;
            case 17: buf = m_scratch.buf.GetBuffer(); break;
            case 18: buf = m_vhsWork.buf.GetBuffer(); break;
            case 19: buf = m_vhsFrame.GetBuffer(); break;
            default: break;
        }
        if (b.descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)
        {
            if (view == VK_NULL_HANDLE)
                throw std::logic_error(std::string("GpuPostChain: no image for binding ") + std::to_string(b.binding)
                                       + " of " + kPassFile[static_cast<size_t>(pass)]);
            imgs.push_back({VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_GENERAL});
            writes.push_back(MakeImageWrite(set, b.binding, b.descriptorType, &imgs.back()));
        }
        else
        {
            if (buf == VK_NULL_HANDLE)
                throw std::logic_error(std::string("GpuPostChain: no buffer for binding ") + std::to_string(b.binding)
                                       + " of " + kPassFile[static_cast<size_t>(pass)]);
            bufs.push_back({buf, 0, VK_WHOLE_SIZE});
            writes.push_back(MakeBufferWrite(set, b.binding, b.descriptorType, &bufs.back()));
        }
    }
    vkUpdateDescriptorSets(m_ctx.device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
    m_sets.emplace(key, set);
    return set;
}

void GpuPostChain::Dispatch(VkCommandBuffer cmd, Pass pass, VkImageView src, VkImageView dst,
                            const void* push, uint32_t gx, uint32_t gy, uint32_t gz)
{
    const PassData& pd = m_pass[static_cast<size_t>(pass)];
    const VkDescriptorSet set = Set(pass, src, dst);
    pd.cp.Bind(cmd, &set, 1);
    if (pd.cp.pushBytes > 0)
    {
        Push zero{};
        const Push& p = push ? *static_cast<const Push*>(push) : zero;
        pd.cp.Push(cmd, p);
    }
    if (gx > 0 && gy > 0 && gz > 0)
        vkCmdDispatch(cmd, gx, gy, gz);
}

void GpuPostChain::RecordFft(VkCommandBuffer cmd, uint32_t n, uint32_t lines, uint32_t elemStride,
                             uint32_t lineStride, uint32_t chanStride, int sign)
{
    Push p{};
    p.n = n; p.logN = Log2(n); p.elemStride = elemStride; p.lineStride = lineStride;
    p.chanStride = chanStride; p.sign = sign;
    Dispatch(cmd, Pass::kFft, VK_NULL_HANDLE, VK_NULL_HANDLE, &p, lines, 3, 1);
    CmdComputeBarrier(cmd);
}

void GpuPostChain::Record(VkCommandBuffer cmd, VkExtent2D active, const PostProcessSettings& settings,
                          uint32_t frameIndex)
{
    if (!m_ready) return;
    PostProcessSettings s = settings;
    s.frameIndex = frameIndex;

    const int w = static_cast<int>(std::min(active.width, m_max.width));
    const int h = static_cast<int>(std::min(active.height, m_max.height));
    if (w <= 0 || h <= 0) return;
    const VkBufferUsageFlags bu = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;

    // ---- host-side models and decisions (everything that may reallocate or submit
    //      happens before the first command is recorded) ----
    // The crack field is permanent once formed: rebuilt and uploaded only when a crack
    // opens (or the size, seed or shear changes). The key is 0 outside the camera style.
    const uint64_t ck = LensCrackKey(s, w, h);
    if (ck != m_crackKey)
    {
        m_crackField = {};
        if (ck != 0)
            BuildLensCrackField(BuildLensCrackNet(s, w, h), s, w, h, m_crackField);
        if (m_crackField.Active())
        {
            Grow(m_crackW, m_crackField.weight.size() * sizeof(float), bu);
            Grow(m_crackS, m_crackField.scatter.size() * sizeof(float), bu);
            Grow(m_crackShift, sizeof(m_crackField.shift), bu);
            UploadOneShot(m_crackW.buf.GetBuffer(), m_crackField.weight.data(), m_crackField.weight.size() * sizeof(float));
            UploadOneShot(m_crackS.buf.GetBuffer(), m_crackField.scatter.data(), m_crackField.scatter.size() * sizeof(float));
            UploadOneShot(m_crackShift.buf.GetBuffer(), m_crackField.shift.data(), sizeof(m_crackField.shift));
        }
        m_crackKey = ck;
    }
    FramePlan plan = PlanFrame(s, w, h, kGpuCaps, PlanModels{&m_crackField});
    m_approx = plan.approx;
    const int mw = plan.mipW, mh = plan.mipH;

    PostFrameGpu F{};
    F.p  = plan.params;
    F.up = plan.upset;
    F.o  = plan.optics;
    F.cf = plan.cam;
    F.lf = plan.link;
    F.w = w; F.h = h; F.mipW = mw; F.mipH = mh;
    F.psfDim = kFlarePsfDim;
    F.invE = 1.0f / std::exp2(s.exposureEV);
    if (plan.cracked)
    {
        F.crackQw = m_crackField.qw; F.crackQh = m_crackField.qh;
        F.crackStep = m_crackField.step; F.crackFrags = m_crackField.nFrag;
    }
    F.smearA = plan.smearA;
    F.smearK = plan.smearK;
    F.cameraComposite = plan.camera ? 1u : 0u;
    F.classicFailure  = plan.classicFailure ? 1u : 0u;   // fused into the composite (kGpuCaps)
    if (plan.Runs(PostStage::Smear))   // sized for the largest frame: a size change does not reallocate
        Grow(m_scratch, static_cast<VkDeviceSize>(m_max.width) * m_max.height * 16, bu);

    // Lens-PSF bloom: the kernel spectrum from the cache, on its grid (the plan's, except while
    // a background rebuild after a settings change still runs). Before a first one: pyramid.
    if (m_ownKernels)
        m_ownKernels->Poll(cmd);
    if (plan.lensBloom)
    {
        LensKernelCache& kernels = m_shared != nullptr ? *m_shared : *m_ownKernels;
        if (const LensKernelCache::Kernel* k = kernels.Get(cmd, s, mw, mh))
        {
            m_kernel = *k;
            const size_t cells = static_cast<size_t>(k->nx) * k->ny;
            Grow(m_fft, std::max(cells, kernels.MaxCells()) * 3 * sizeof(Cplx), bu);
            F.lensNx = static_cast<int>(k->nx);
            F.lensNy = static_cast<int>(k->ny);
            F.lensInvN = 1.0f / static_cast<float>(cells);
        }
        else
        {
            plan.lensBloom = false;
            F.p.bloomMode  = kBloomPyramid;
        }
    }

    // Flare: the lens model, the explicit lights (the plan never scans the HDR here), the ghosts.
    int numGhosts = 0;
    if (plan.Runs(PostStage::Flare))
    {
        if (!m_flareModel.valid || m_flareModel.hash != LensFlareModelHash(s))
            BuildLensFlareModel(s, m_flareModel);
        if (!m_flareModel.psf.empty() && (!m_psfValid || m_psfUploaded != m_flareModel.hash))
            UploadPsf(m_flareModel);
        F.hasPsf = m_flareModel.psf.empty() ? 0u : 1u;
        F.psfDim = m_flareModel.psfDim;

        PostProcessSettings es = s;
        es.autoSourcesEnable = plan.autoSources;
        F.numEmitters = ExtractFlareEmitters(nullptr, w, h, es, m_emitterScratch.data(), kMaxFlareEmitters);
        numGhosts = std::min(static_cast<int>(m_flareModel.ghosts.size()), kMaxFlareGhosts);
        F.numGhosts = numGhosts;
    }

    // VHS: the work buffer (planes + per-row arrays, zeroed every frame like the CPU's, so
    // both start from the same state).
    const bool vhs = plan.Runs(PostStage::Vhs);
    const VhsFrame& vf = plan.vhs;
    VkDeviceSize vhsBytes = 0;
    if (vhs)
    {
        vhsBytes = static_cast<VkDeviceSize>(VhsWorkFloats(vf)) * sizeof(float);
        Grow(m_vhsWork, vhsBytes, bu);
    }
    const bool link = plan.Runs(PostStage::Link);

    // ---- record ----
    const VkImageView stress   = plan.Runs(PostStage::Optics) ? m_optics.GetView() : m_input;
    const VkImageView bloomSrc = plan.Runs(PostStage::Hits) ? m_hits.GetView() : stress;
    const uint32_t gw = Groups(static_cast<uint32_t>(w), 8), gh = Groups(static_cast<uint32_t>(h), 8);

    CmdUpload(cmd, m_frame.GetBuffer(), &F, sizeof(F));
    if (F.numEmitters > 0)
        CmdUpload(cmd, m_emitters.GetBuffer(), m_emitterScratch.data(), sizeof(FlareEmitter) * F.numEmitters);
    if (numGhosts > 0)
        CmdUpload(cmd, m_ghosts.GetBuffer(), m_flareModel.ghosts.data(), sizeof(FlareGhost) * numGhosts);

    // The output (and the link's copy) are rewritten: old contents discarded.
    for (VkImage img : {m_out.GetImage(), m_tmp.GetImage()})
        CmdImageBarrier(cmd, img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                        VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
    CmdComputeBarrier(cmd);    // the input's writes

    if (plan.Runs(PostStage::Optics))
    {
        Dispatch(cmd, Pass::kOptics, VK_NULL_HANDLE, m_optics.GetView(), nullptr, gw, gh, 1);
        CmdComputeBarrier(cmd);
    }
    if (plan.Runs(PostStage::Smear))
    {
        Dispatch(cmd, Pass::kSmear, stress, VK_NULL_HANDLE, nullptr, Groups(static_cast<uint32_t>(w), 64), 1, 1);
        CmdComputeBarrier(cmd);
    }
    if (plan.Runs(PostStage::Hits))
    {
        Dispatch(cmd, Pass::kHits, stress, m_hits.GetView(), nullptr, gw, gh, 1);
        CmdComputeBarrier(cmd);
    }

    if (plan.lensBloom)
    {
        const uint32_t nx = m_kernel.nx, ny = m_kernel.ny;
        Push p{};
        p.srcW = w; p.srcH = h; p.dstW = mw; p.dstH = mh;
        Dispatch(cmd, Pass::kLensLoad, bloomSrc, VK_NULL_HANDLE, &p, Groups(nx, 16), Groups(ny, 16), 3);
        CmdComputeBarrier(cmd);
        // Forward: the image rows (the rest of the grid is zero), then every column.
        RecordFft(cmd, nx, static_cast<uint32_t>(mh), 1, nx, nx * ny, -1);
        RecordFft(cmd, ny, nx, nx, 1, nx * ny, -1);
        Push m{};
        m.n = nx * ny * 3;
        Dispatch(cmd, Pass::kFftMul, VK_NULL_HANDLE, VK_NULL_HANDLE, &m, Groups(m.n, 1024), 1, 1);
        CmdComputeBarrier(cmd);
        // Inverse: every column, then only the rows the image needs.
        RecordFft(cmd, ny, nx, nx, 1, nx * ny, +1);
        RecordFft(cmd, nx, static_cast<uint32_t>(mh), 1, nx, nx * ny, +1);
        Dispatch(cmd, Pass::kLensStore, VK_NULL_HANDLE, m_bloom[0].GetView(), &p,
                 Groups(static_cast<uint32_t>(mw), 8), Groups(static_cast<uint32_t>(mh), 8), 1);
        CmdComputeBarrier(cmd);
    }
    else if (plan.Runs(PostStage::Bloom))
    {
        int lw[kBloomLevels], lh[kBloomLevels];
        for (int i = 0; i < kBloomLevels; ++i)
        {
            lw[i] = static_cast<int>(BloomMipDim(static_cast<uint32_t>(w), i));
            lh[i] = static_cast<int>(BloomMipDim(static_cast<uint32_t>(h), i));
        }
        Push p{};
        p.srcW = w; p.srcH = h; p.dstW = lw[0]; p.dstH = lh[0];
        Dispatch(cmd, Pass::kBright, bloomSrc, m_bloom[0].GetView(), &p,
                 Groups(static_cast<uint32_t>(lw[0]), 8), Groups(static_cast<uint32_t>(lh[0]), 8), 1);
        CmdComputeBarrier(cmd);
        for (int l = 1; l < kBloomLevels; ++l)
        {
            p.srcW = lw[l - 1]; p.srcH = lh[l - 1]; p.dstW = lw[l]; p.dstH = lh[l];
            Dispatch(cmd, Pass::kDown, m_bloom[l - 1].GetView(), m_bloom[l].GetView(), &p,
                     Groups(static_cast<uint32_t>(lw[l]), 8), Groups(static_cast<uint32_t>(lh[l]), 8), 1);
            CmdComputeBarrier(cmd);
        }
        for (int c = kBloomLevels - 1; c >= 1; --c)
        {
            p.srcW = lw[c]; p.srcH = lh[c]; p.dstW = lw[c - 1]; p.dstH = lh[c - 1];
            Dispatch(cmd, Pass::kUp, m_bloom[c].GetView(), m_bloom[c - 1].GetView(), &p,
                     Groups(static_cast<uint32_t>(lw[c - 1]), 8), Groups(static_cast<uint32_t>(lh[c - 1]), 8), 1);
            CmdComputeBarrier(cmd);
        }
    }

    if (plan.Runs(PostStage::Flare))
    {
        Dispatch(cmd, Pass::kFlare, VK_NULL_HANDLE, VK_NULL_HANDLE, nullptr,
                 Groups(static_cast<uint32_t>(mw), 8), Groups(static_cast<uint32_t>(mh), 8), 1);
        CmdComputeBarrier(cmd);
    }

    // With VHS the graded image goes to a free full-size image (the hits are consumed by
    // the bloom by now) and the VHS display stage writes the output.
    const VkImageView graded = !vhs ? m_out.GetView() : link ? m_hits.GetView() : m_tmp.GetView();
    Dispatch(cmd, Pass::kComposite, stress, link ? m_tmp.GetView() : graded, nullptr, gw, gh, 1);
    CmdComputeBarrier(cmd);
    if (link)
    {
        Dispatch(cmd, Pass::kLink, m_tmp.GetView(), graded, nullptr, gw, gh, 1);
        CmdComputeBarrier(cmd);
    }
    if (vhs)
    {
        CmdUpload(cmd, m_vhsFrame.GetBuffer(), &vf, sizeof(vf));
        CmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT,
                         VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        vkCmdFillBuffer(cmd, m_vhsWork.buf.GetBuffer(), 0, vhsBytes, 0u);
        CmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                         VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
        auto stage = [&](uint32_t st, uint32_t gen) {
            const uint32_t threads = VhsStageThreads(&vf, st);
            const uint32_t groups = Groups(threads, 64);
            const uint32_t gx = std::min(groups, 1024u);
            Push p{};
            p.n = st;
            p.elemStride = gen;
            p.lineStride = gx;
            Dispatch(cmd, Pass::kVhs, graded, m_out.GetView(), &p, gx, Groups(groups, gx), 1);
            CmdComputeBarrier(cmd);
        };
        stage(kVhsStSource, 0);
        for (uint32_t g = 0; g < vf.gens; ++g)
            for (uint32_t st = kVhsStRecord; st <= kVhsStOut; ++st)
                stage(st, g);
        stage(kVhsStDisplay, 0);
    }
}

} // namespace bhr
