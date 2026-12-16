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
// garbage on the GPU, so any change to these structs must keep the asserts true).
static_assert(sizeof(PostFrameGpu) == 1340, "PostFrameGpu layout (Post/PostGpu.hlsli)");
static_assert(offsetof(PostFrameGpu, cf) == 292 && offsetof(PostFrameGpu, lf) == 876
              && offsetof(PostFrameGpu, w) == 1260, "PostFrameGpu member offsets");
static_assert(sizeof(FlareEmitter) == 28 && sizeof(FlareGhost) == 36, "flare struct strides");
static_assert(kCrackBinsGpu == kCrackBins, "crack bins (Post/PostGpu.hlsli vs LensCrack.h)");

// Must match PostPush in Post/PostGpu.hlsli.
struct Push
{
    int32_t  srcW = 0, srcH = 0, dstW = 0, dstH = 0;
    uint32_t n = 0, logN = 0, elemStride = 0, lineStride = 0, chanStride = 0;
    int32_t  sign = 0;
    uint32_t pad0 = 0, pad1 = 0;
};

const char* const kPassFile[] = {
    "PostOptics", "PostSmear", "PostHits", "PostBloomBright", "PostBloomDown", "PostBloomUp",
    "PostLensLoad", "PostFft", "PostFftMul", "PostLensStore", "PostFlare", "PostComposite", "PostLink",
    "PostVhs",
};
static_assert(sizeof(kPassFile) / sizeof(kPassFile[0]) == 14, "one shader per pass");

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
    for (GrowBuffer* b : {&m_crackW, &m_crackS, &m_crackShift, &m_fft, &m_kernel, &m_scratch, &m_vhsWork})
        Grow(*b, 256, bu);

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
    m_lensKernelHash = 0;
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
    for (GrowBuffer* b : {&m_crackW, &m_crackS, &m_crackShift, &m_fft, &m_kernel, &m_scratch, &m_vhsWork})
    {
        b->buf.Destroy(al);
        b->capacity = 0;
    }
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
    const auto key = std::make_tuple(static_cast<int>(pass), src, dst);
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
            case 15: buf = m_kernel.buf.GetBuffer(); break;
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
    const int mw = static_cast<int>(BloomMipDim(static_cast<uint32_t>(w), 0));
    const int mh = static_cast<int>(BloomMipDim(static_cast<uint32_t>(h), 0));
    const VkBufferUsageFlags bu = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    m_approx = 0;

    PostFrameGpu F{};
    F.p = MakePostParams(s);
    F.w = w; F.h = h; F.mipW = mw; F.mipH = mh;
    F.psfDim = kFlarePsfDim;
    F.invE = 1.0f / std::exp2(s.exposureEV);

    // ---- host-side decisions and models (everything that may reallocate or submit
    //      happens before the first command is recorded) ----
    const bool camera = CameraStressActive(s);
    bool opticsPass = false, smear = false;
    if (camera)
    {
        F.o = BuildCamOptics(s, w, h);
        // The crack field is permanent once formed: rebuilt and uploaded only when a
        // crack opens (or the size, seed or shear changes).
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
        const bool cracked = m_crackField.Active();
        if (cracked)
        {
            F.crackQw = m_crackField.qw; F.crackQh = m_crackField.qh;
            F.crackStep = m_crackField.step; F.crackFrags = m_crackField.nFrag;
            for (float t : m_crackField.binTotal)
                if (t > 0.0f) { m_approx |= kApproxCrackScatter; break; }
        }
        opticsPass = F.o.active != 0u || cracked;

        F.cf = BuildCamFrame(s, w, h);
        smear = F.cf.sat < 1e3f && F.cf.reset == 0u;
        F.cf.hasSmear = smear ? 1u : 0u;
        if (smear)
        {
            F.smearA = std::exp(-1.0f / std::max(F.cf.bloomLen, 0.5f));
            F.smearK = 0.5f * (1.0f - F.smearA) / F.smearA;
            Grow(m_scratch, static_cast<VkDeviceSize>(w) * h * 16, bu);
        }
        F.cameraComposite = 1u;
    }
    else
        F.up = SensorUpsetAt(s);

    if (s.glitchStyle == PostProcessSettings::GlitchStyle::Classic)
        F.classicFailure = s.stressThermal > 0.0f ? 1u : 0u;
    else
        F.lf = BuildLinkFrame(s, w, h);
    const bool link = F.lf.active != 0u;
    const bool hits = s.stressRadiation > 0.0f && s.bloomEnable;

    // Lens-PSF bloom: grid, kernel spectrum.
    bool lens = s.bloomEnable && s.bloomMode == PostProcessSettings::BloomMode::Lens;
    LensBloomGrid grid{};
    if (lens)
    {
        grid = LensBloomGridSize(s, mw, mh);
        if (grid.nx > static_cast<size_t>(kPostFftMaxN) || grid.ny > static_cast<size_t>(kPostFftMaxN))
        {
            lens = false;
            m_approx |= kApproxLensGridLimit;
            F.p.bloomMode = kBloomPyramid;
        }
    }
    if (lens)
    {
        const size_t cells = grid.nx * grid.ny;
        Grow(m_fft, cells * 3 * sizeof(Cplx), bu);
        const bool fresh = Grow(m_kernel, cells * 3 * sizeof(Cplx), bu);
        const uint64_t kh = LensKernelHash(s, grid.nx, grid.ny, mh);
        if (fresh || kh != m_lensKernelHash)
        {
            BuildLensKernel(s, grid.nx, grid.ny, mh, m_flareModel, m_lensKernel);
            std::vector<Cplx> all;
            all.reserve(cells * 3);
            for (const auto& k : m_lensKernel) all.insert(all.end(), k.begin(), k.end());
            UploadOneShot(m_kernel.buf.GetBuffer(), all.data(), all.size() * sizeof(Cplx));
            m_lensKernelHash = kh;
        }
        F.lensNx = static_cast<int>(grid.nx);
        F.lensNy = static_cast<int>(grid.ny);
        F.lensInvN = 1.0f / static_cast<float>(cells);
    }

    // Flare: the lens model, the explicit lights, the ghost table.
    int numGhosts = 0;
    if (s.flareEnable)
    {
        if (!m_flareModel.valid || m_flareModel.hash != LensFlareModelHash(s))
            BuildLensFlareModel(s, m_flareModel);
        if (!m_flareModel.psf.empty() && (!m_psfValid || m_psfUploaded != m_flareModel.hash))
            UploadPsf(m_flareModel);
        F.hasPsf = m_flareModel.psf.empty() ? 0u : 1u;
        F.psfDim = m_flareModel.psfDim;

        PostProcessSettings explicitOnly = s;
        explicitOnly.autoSourcesEnable = false;   // the HDR scan needs the image on the host
        if (s.autoSourcesEnable) m_approx |= kApproxAutoSources;
        F.numEmitters = ExtractFlareEmitters(nullptr, w, h, explicitOnly, m_emitterScratch.data(), kMaxFlareEmitters);

        numGhosts = std::min(static_cast<int>(m_flareModel.ghosts.size()), kMaxFlareGhosts);
        F.numGhosts = numGhosts;
        if (s.ghostsEnable && s.ghostSource == PostProcessSettings::GhostSource::Image)
        {
            m_approx |= kApproxImageGhosts;
            F.p.ghostSource = kGhostPoints;      // live: the point ghosts of the explicit lights
        }
    }

    // VHS: the frame block and the work buffer (planes + per-row arrays, zeroed every frame
    // like the CPU's, so both start from the same state).
    const bool vhs = s.vhsEnable && s.vhsWear > 0.0f;
    VhsFrame vf{};
    VkDeviceSize vhsBytes = 0;
    if (vhs)
    {
        vf = BuildVhsFrame(s, w, h);
        vhsBytes = static_cast<VkDeviceSize>(VhsWorkFloats(vf)) * sizeof(float);
        Grow(m_vhsWork, vhsBytes, bu);
    }

    // ---- record ----
    const VkImageView stress   = opticsPass ? m_optics.GetView() : m_input;
    const VkImageView bloomSrc = hits ? m_hits.GetView() : stress;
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

    if (opticsPass)
    {
        Dispatch(cmd, Pass::kOptics, VK_NULL_HANDLE, m_optics.GetView(), nullptr, gw, gh, 1);
        CmdComputeBarrier(cmd);
    }
    if (smear)
    {
        Dispatch(cmd, Pass::kSmear, stress, VK_NULL_HANDLE, nullptr, Groups(static_cast<uint32_t>(w), 64), 1, 1);
        CmdComputeBarrier(cmd);
    }
    if (hits)
    {
        Dispatch(cmd, Pass::kHits, stress, m_hits.GetView(), nullptr, gw, gh, 1);
        CmdComputeBarrier(cmd);
    }

    if (s.bloomEnable && lens)
    {
        const uint32_t nx = static_cast<uint32_t>(grid.nx), ny = static_cast<uint32_t>(grid.ny);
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
    else if (s.bloomEnable)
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

    if (s.flareEnable)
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
