#pragma once

#include "Renderer/Buffer.h"
#include "Renderer/ComputePass.h"

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace bhr {

class SkyRenderer
{
public:
    SkyRenderer();
    ~SkyRenderer();

    SkyRenderer(const SkyRenderer&) = delete;
    SkyRenderer& operator=(const SkyRenderer&) = delete;

    /// Generate procedural starfield cubemap.
    // Bakes the procedural sky into the cubemap. The generated sky is the physical starfield,
    // drawn per ray, so by default the bake is a stub (a few pixels a face); the full-size bake
    // (kFaceSize) is only for VR, which samples a texture instead of tracing the stars.
    void Init(VkDevice device, VmaAllocator allocator, VkQueue queue, uint32_t queueFamily,
              uint32_t faceSize = kStubFaceSize);

    /// Load cubemap from an equirectangular panorama file (hdr/jpg/png/exr —
    /// see ImageLoader for per-format handling).
    void InitFromFile(VkDevice device, VmaAllocator allocator,
                      VkQueue queue, uint32_t queueFamily,
                      const std::string& hdrPath);

    /// Load cubemap from 6 separate face images (hdr/jpg/png/exr per face,
    /// mixed formats allowed). Face order matches EquirectToCube.hlsl's
    /// faceIndex convention: [0]=+X [1]=-X [2]=+Y [3]=-Y [4]=+Z [5]=-Z
    /// (right/left/up/down/front/back). All 6 must be the same square
    /// resolution; that resolution becomes the cubemap's face size.
    void InitFromCubeFaces(VkDevice device, VmaAllocator allocator,
                           VkQueue queue, uint32_t queueFamily,
                           const std::array<std::string, 6>& facePaths);

    /// Load a cubemap from a SINGLE merged image whose layout is auto-detected
    /// from its aspect ratio: horizontal cross (4:3), vertical cross (3:4),
    /// 6x1 / 1x6 strip, or 3x2 / 2x3 grid. The image is sliced into 6 square
    /// faces in the same [+X,-X,+Y,-Y,+Z,-Z] order as InitFromCubeFaces.
    void InitFromMergedCube(VkDevice device, VmaAllocator allocator,
                            VkQueue queue, uint32_t queueFamily,
                            const std::string& path);

    void Shutdown(VkDevice device, VmaAllocator allocator);

    VkImageView GetCubemapView() const { return m_cubemapView; }
    VkImageView GetCubemapArrayView() const { return m_cubemapViewArray; }
    VkSampler   GetSampler() const { return m_sampler; }
    uint32_t    GetFaceSize() const { return m_faceSize; }

private:
    // Face size of the BAKED / converted cubemap. The default sky is procedural (it is
    // evaluated per ray, see BlackHoleParams::skyProcedural), so this cubemap is the
    // texture-mode fallback and the target for equirect conversion; 8k keeps it at
    // ~2.1 GB with mips (16k was ~8.6 GB). 6-face / merged-cube files keep their own
    // native resolution.
    static constexpr uint32_t kFaceSize  = 8192;
public:
    static constexpr uint32_t kBakeFaceSize = kFaceSize;     // the full-size bake
    static constexpr uint32_t kStubFaceSize = 16;            // the stub: the sky is per ray
private:
    // The bake evaluates SkyColor(), which already contains the procedural star
    // field, so the legacy catalog splat pass (StarGen.hlsl) is off. It is kept for
    // A/B against the catalog look; flipping this re-enables it (and doubles the stars).
    static constexpr bool     kSplatCatalogStars = false;
    static constexpr uint32_t kStarCount = kSplatCatalogStars ? 1500000 : 1;

    struct GpuStar
    {
        float dirX, dirY, dirZ;
        float brightness;
        float r, g, b;
        float pad;
    };

    void GenerateStarBuffer(VkDevice device, VmaAllocator allocator);
    void CreateCubemapImage(VkDevice device, VmaAllocator allocator, uint32_t faceSize);
    void CreatePipelines(VkDevice device);
    void DispatchGeneration(VkDevice device, VkQueue queue, uint32_t queueFamily);
    void CreateSampler(VkDevice device);
    void RecordMipChain(VkCommandBuffer cmd, VkImageLayout mip0Layout);
    void CleanupPipelines(VkDevice device);

    void DispatchEquirectConversion(VkDevice device, VmaAllocator allocator,
                                    VkQueue queue, uint32_t queueFamily,
                                    const std::string& hdrPath);

    // Uploads 6 pre-loaded, linear RGBA-float faces directly into the
    // cubemap's array layers (no compute conversion pass needed — the
    // source images are already cube faces). `faceRGBA[i]` must hold
    // exactly faceSize*faceSize*4 floats.
    void UploadCubeFaces(VkDevice device, VmaAllocator allocator,
                        VkQueue queue, uint32_t queueFamily,
                        const std::array<std::vector<float>, 6>& faceRGBA,
                        uint32_t faceSize);

    // Cubemap
    uint32_t      m_faceSize          = kFaceSize; // actual resolution; only
                                                    // differs from kFaceSize
                                                    // after InitFromCubeFaces
    uint32_t      m_mipLevels         = 1;         // set by CreateCubemapImage
    VkImage       m_cubemapImage      = VK_NULL_HANDLE;
    VmaAllocation m_cubemapAllocation  = VK_NULL_HANDLE;
    VkImageView   m_cubemapViewArray  = VK_NULL_HANDLE;  // 2D array view for compute write
    VkImageView   m_cubemapView       = VK_NULL_HANDLE;  // Cube view for sampling
    VkSampler     m_sampler           = VK_NULL_HANDLE;

    // Star buffer
    Buffer m_starBuffer;

    // Pipelines (used during init, cleaned up after)
    ComputePass           m_bgPass;        // SkyBackground: set 0 = cubemap
    ComputePass           m_genPass;       // StarGen: set 0 = cubemap + star buffer
    ComputePass           m_ppPass;        // SkyPostProcess: set 0 = cubemap
    VkDescriptorPool      m_genPool        = VK_NULL_HANDLE;
    VkDescriptorSet       m_bgDS           = VK_NULL_HANDLE;
    VkDescriptorSet       m_genDS          = VK_NULL_HANDLE;
    VkDescriptorSet       m_ppDS           = VK_NULL_HANDLE;
};

} // namespace bhr
