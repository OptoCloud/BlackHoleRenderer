#include "SkyRenderer.h"
#include "Renderer/VkHelpers.h"

#include "Assets/ImageLoader.h"
#include "Sky/SkyGenCore.h"
#include "Utils/Half.h"
#include "Utils/Log.h"
#include "Utils/Math.h"
#include "Renderer/VkCheck.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <random>
#include <stdexcept>

namespace bhr {


SkyRenderer::SkyRenderer() = default;
SkyRenderer::~SkyRenderer() = default;

void SkyRenderer::Init(VkDevice device, VmaAllocator allocator,
                       VkQueue queue, uint32_t queueFamily, uint32_t faceSize)
{
    m_faceSize = faceSize;
    LOG_INFO("SkyRenderer: generating the sky cubemap ({}x{} per face)...", m_faceSize, m_faceSize);

    GenerateStarBuffer(device, allocator);
    CreateCubemapImage(device, allocator, m_faceSize);
    CreatePipelines(device);
    DispatchGeneration(device, queue, queueFamily);
    CreateSampler(device);
    CleanupPipelines(device);

    // Free star buffer after generation — not needed at runtime
    m_starBuffer.Destroy(allocator);

    LOG_INFO("SkyRenderer: cubemap ready (GPU generated).");
}

void SkyRenderer::Shutdown(VkDevice device, VmaAllocator allocator)
{
    if (m_sampler)        { vkDestroySampler(device, m_sampler, nullptr); m_sampler = VK_NULL_HANDLE; }
    if (m_cubemapView)    { vkDestroyImageView(device, m_cubemapView, nullptr); m_cubemapView = VK_NULL_HANDLE; }
    if (m_cubemapViewArray) { vkDestroyImageView(device, m_cubemapViewArray, nullptr); m_cubemapViewArray = VK_NULL_HANDLE; }
    if (m_cubemapImage)   { vmaDestroyImage(allocator, m_cubemapImage, m_cubemapAllocation); m_cubemapImage = VK_NULL_HANDLE; }
    m_starBuffer.Destroy(allocator);
}

void SkyRenderer::GenerateStarBuffer(VkDevice device, VmaAllocator allocator)
{
    // The catalog (galactic disk + bulge + halo + clusters, dimmed and reddened by
    // the same dust field SkyBackground paints) is shared with the CPU sky path;
    // sky::CatalogStar is laid out as the StarGen.hlsl `Star` struct.
    static_assert(sizeof(sky::CatalogStar) == sizeof(GpuStar), "catalog/GPU star layout mismatch");
    const std::vector<sky::CatalogStar> stars = sky::GenerateStarCatalog(static_cast<int>(kStarCount), 42);

    VkDeviceSize bufSize = kStarCount * sizeof(GpuStar);
    m_starBuffer.Create(allocator, bufSize,
                        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                        VMA_MEMORY_USAGE_CPU_TO_GPU);

    void* mapped = m_starBuffer.Map(allocator);
    std::memcpy(mapped, stars.data(), bufSize);
    m_starBuffer.Unmap(allocator);
}

void SkyRenderer::CreateCubemapImage(VkDevice device, VmaAllocator allocator, uint32_t faceSize)
{
    m_faceSize = faceSize;
    // Mip chain down to 64 px faces. The transport shaders pick a LOD that matches
    // each pixel's footprint on the sky, which is what actually antialiases the
    // star field (a 1080p screen pixel spans several texels of an 8k face).
    m_mipLevels = 1;
    for (uint32_t d = faceSize; d > 64; d >>= 1) ++m_mipLevels;

    VkImageCreateInfo imageInfo{};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = VK_FORMAT_B10G11R11_UFLOAT_PACK32; // RGB HDR, no alpha (half the VRAM of RGBA16F)
    imageInfo.extent = {faceSize, faceSize, 1};
    imageInfo.mipLevels = m_mipLevels;
    imageInfo.arrayLayers = 6;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT
                    | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT; // mip blits
    imageInfo.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;

    VmaAllocationCreateInfo allocInfo{};
    allocInfo.usage = VMA_MEMORY_USAGE_GPU_ONLY;

    if (vmaCreateImage(allocator, &imageInfo, &allocInfo,
                       &m_cubemapImage, &m_cubemapAllocation, nullptr) != VK_SUCCESS)
        throw std::runtime_error("SkyRenderer: failed to create cubemap image");

    // 2D array view for compute shader writes
    VkImageViewCreateInfo arrayViewInfo{};
    arrayViewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    arrayViewInfo.image = m_cubemapImage;
    arrayViewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    arrayViewInfo.format = VK_FORMAT_B10G11R11_UFLOAT_PACK32;
    arrayViewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    arrayViewInfo.subresourceRange.levelCount = 1;
    arrayViewInfo.subresourceRange.layerCount = 6;

    if (vkCreateImageView(device, &arrayViewInfo, nullptr, &m_cubemapViewArray) != VK_SUCCESS)
        throw std::runtime_error("SkyRenderer: failed to create array image view");

    // Cube view for sampling
    VkImageViewCreateInfo cubeViewInfo = arrayViewInfo;
    cubeViewInfo.viewType = VK_IMAGE_VIEW_TYPE_CUBE;
    cubeViewInfo.subresourceRange.levelCount = m_mipLevels;

    if (vkCreateImageView(device, &cubeViewInfo, nullptr, &m_cubemapView) != VK_SUCCESS)
        throw std::runtime_error("SkyRenderer: failed to create cube image view");
}

void SkyRenderer::CreatePipelines(VkDevice device)
{
    // Layouts reflected from the SPIR-V. No pipeline cache: these run once per bake.
    m_bgPass.Create(device, nullptr, "Shaders/FlatSpace/SkyBackground.spv", 1);
    m_genPass.Create(device, nullptr, "Shaders/FlatSpace/StarGen.spv", 1);
    m_ppPass.Create(device, nullptr, "Shaders/FlatSpace/SkyPostProcess.spv", 1);

    // Descriptor pool
    const std::array<VkDescriptorPoolSize, 2> poolSizes = {{
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 6},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2},
    }};
    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.maxSets = 6;
    poolInfo.poolSizeCount = 2;
    poolInfo.pPoolSizes = poolSizes.data();
    VK_CHECK(vkCreateDescriptorPool(device, &poolInfo, nullptr, &m_genPool));

    // Allocate descriptor sets
    auto allocDS = [&](VkDescriptorSetLayout layout) {
        VkDescriptorSetAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        ai.descriptorPool = m_genPool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &layout;
        VkDescriptorSet ds = VK_NULL_HANDLE;
        VK_CHECK(vkAllocateDescriptorSets(device, &ai, &ds));
        return ds;
    };
    m_bgDS  = allocDS(m_bgPass.SetLayout(0));
    m_genDS = allocDS(m_genPass.SetLayout(0));
    m_ppDS  = allocDS(m_ppPass.SetLayout(0));

    // Write BG DS
    VkDescriptorImageInfo bgImgInfo{};
    bgImgInfo.imageView = m_cubemapViewArray;
    bgImgInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    VkWriteDescriptorSet bgWrite{};
    bgWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    bgWrite.dstSet = m_bgDS;
    bgWrite.dstBinding = 0;
    bgWrite.descriptorCount = 1;
    bgWrite.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    bgWrite.pImageInfo = &bgImgInfo;
    vkUpdateDescriptorSets(device, 1, &bgWrite, 0, nullptr);

    // Write gen DS
    VkDescriptorImageInfo imgInfo{};
    imgInfo.imageView = m_cubemapViewArray;
    imgInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    VkDescriptorBufferInfo bufInfo{};
    bufInfo.buffer = m_starBuffer.GetBuffer();
    bufInfo.range = kStarCount * sizeof(GpuStar);

    std::array<VkWriteDescriptorSet, 2> genWrites{};
    genWrites[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    genWrites[0].dstSet = m_genDS;
    genWrites[0].dstBinding = 0;
    genWrites[0].descriptorCount = 1;
    genWrites[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    genWrites[0].pImageInfo = &imgInfo;
    genWrites[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    genWrites[1].dstSet = m_genDS;
    genWrites[1].dstBinding = 1;
    genWrites[1].descriptorCount = 1;
    genWrites[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    genWrites[1].pBufferInfo = &bufInfo;
    vkUpdateDescriptorSets(device, 2, genWrites.data(), 0, nullptr);

    // Write pp DS
    VkWriteDescriptorSet ppWrite{};
    ppWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    ppWrite.dstSet = m_ppDS;
    ppWrite.dstBinding = 0;
    ppWrite.descriptorCount = 1;
    ppWrite.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    ppWrite.pImageInfo = &imgInfo;
    vkUpdateDescriptorSets(device, 1, &ppWrite, 0, nullptr);
}

void SkyRenderer::DispatchGeneration(VkDevice device, VkQueue queue, uint32_t queueFamily)
{
    OneShot shot = BeginOneShot(device, queue, queueFamily);
    VkCommandBuffer cmd = shot.cmd;

    // Transition cubemap to GENERAL for compute writes
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrier.image = m_cubemapImage;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 6;
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);

    uint32_t groups = (m_faceSize + 7) / 8;

    VkMemoryBarrier memBarrier{};
    memBarrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;

    // Pass 1: Background fill — dispatch per face
    m_bgPass.Bind(cmd, &m_bgDS, 1);

    for (uint32_t face = 0; face < 6; face++)
    {
        struct { uint32_t faceSize, faceIndex; } pc = { m_faceSize, face };
        m_bgPass.Push(cmd, pc);
        vkCmdDispatch(cmd, groups, groups, 1);
    }

    // Barrier: background done -> star splatting
    memBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    memBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 1, &memBarrier, 0, nullptr, 0, nullptr);

    // Pass 2: Star splatting — 1 thread per star (star-centric, fast!)
    m_genPass.Bind(cmd, &m_genDS, 1);

    {
        // Point-ish star splat ~ the screen minification footprint (so stars
        // survive 16k->1080p point-sampling without mips; dense-disk overlap then
        // reads as a galactic glow). ~6 px-equivalent at 16k.
        struct { uint32_t faceSize, starCount; float starSigma, pad; } pc = {
            m_faceSize, kStarCount, m_faceSize * (6.0f / 16384.0f), 0.f
        };
        m_genPass.Push(cmd, pc);
        uint32_t starGroups = (kStarCount + 63) / 64;
        if (kSplatCatalogStars)
            vkCmdDispatch(cmd, starGroups, 1, 1);
    }

    // Barrier: stars done -> post-process
    memBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    memBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 1, &memBarrier, 0, nullptr, 0, nullptr);

    // Pass 3: Post-process (bloom + color grade) — dispatch per face
    m_ppPass.Bind(cmd, &m_ppDS, 1);

    for (uint32_t face = 0; face < 6; face++)
    {
        // Glow radius scales with resolution but is capped: SkyPostProcess does an
        // O(radius^2) per-pixel gather per face, and an uncapped 8x bump at 16k
        // would push a single face dispatch past the GPU watchdog (TDR) timeout.
        const float bloomRadius = std::min(m_faceSize * (3.0f / 2048.0f), 8.0f);
        struct { uint32_t faceSize, faceIndex; float bloomRadius, bloomIntensity; } pc = {
            m_faceSize, face, bloomRadius, 0.4f
        };
        m_ppPass.Push(cmd, pc);
        vkCmdDispatch(cmd, groups, groups, 1);
    }

    // Build the mip chain and leave every level SHADER_READ_ONLY for sampling.
    RecordMipChain(cmd, VK_IMAGE_LAYOUT_GENERAL);

    EndOneShot(shot);     // logs if the GPU work failed

}

// Records: mip 0 (currently in `mip0Layout`, fully written) -> linear-filtered blits
// down the chain -> every level in SHADER_READ_ONLY_OPTIMAL. Each blit halves all six
// faces at once. A 2x2 box per level is a fine prefilter for a sky; its only flaw is
// that it does not filter ACROSS cube-face seams, which costs a sub-texel error at
// the coarse levels and is invisible on a star field.
void SkyRenderer::RecordMipChain(VkCommandBuffer cmd, VkImageLayout mip0Layout)
{
    auto levelBarrier = [&](uint32_t level, VkImageLayout from, VkImageLayout to,
                            VkAccessFlags srcAccess, VkAccessFlags dstAccess) {
        VkImageMemoryBarrier b{};
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.oldLayout = from;
        b.newLayout = to;
        b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = m_cubemapImage;
        b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        b.subresourceRange.baseMipLevel = level;
        b.subresourceRange.levelCount = 1;
        b.subresourceRange.layerCount = 6;
        b.srcAccessMask = srcAccess;
        b.dstAccessMask = dstAccess;
        vkCmdPipelineBarrier(cmd,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT
                                 | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &b);
    };

    const VkAccessFlags mip0Access = (mip0Layout == VK_IMAGE_LAYOUT_GENERAL)
        ? VK_ACCESS_SHADER_WRITE_BIT : VK_ACCESS_TRANSFER_WRITE_BIT;
    levelBarrier(0, mip0Layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, mip0Access, VK_ACCESS_TRANSFER_READ_BIT);

    int32_t srcDim = static_cast<int32_t>(m_faceSize);
    for (uint32_t level = 1; level < m_mipLevels; ++level)
    {
        const int32_t dstDim = std::max(srcDim / 2, 1);
        levelBarrier(level, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                     0, VK_ACCESS_TRANSFER_WRITE_BIT);

        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, 6};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level,     0, 6};
        blit.srcOffsets[1] = {srcDim, srcDim, 1};
        blit.dstOffsets[1] = {dstDim, dstDim, 1};
        vkCmdBlitImage(cmd, m_cubemapImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       m_cubemapImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);

        // This level becomes the source of the next one.
        levelBarrier(level, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                     VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        srcDim = dstDim;
    }

    for (uint32_t level = 0; level < m_mipLevels; ++level)
        levelBarrier(level, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT);
}

void SkyRenderer::CreateSampler(VkDevice device)
{
    VkSamplerCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    info.magFilter = VK_FILTER_LINEAR;
    info.minFilter = VK_FILTER_LINEAR;
    info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    info.minLod = 0.0f;
    info.maxLod = VK_LOD_CLAMP_NONE;   // the shaders choose the LOD explicitly

    if (vkCreateSampler(device, &info, nullptr, &m_sampler) != VK_SUCCESS)
        throw std::runtime_error("SkyRenderer: failed to create sampler");
}

void SkyRenderer::CleanupPipelines(VkDevice device)
{
    m_bgPass.Destroy(device);
    m_genPass.Destroy(device);
    m_ppPass.Destroy(device);
    if (m_genPool) { vkDestroyDescriptorPool(device, m_genPool, nullptr); m_genPool = VK_NULL_HANDLE; }
}

void SkyRenderer::InitFromFile(VkDevice device, VmaAllocator allocator,
                               VkQueue queue, uint32_t queueFamily,
                               const std::string& hdrPath)
{
    LOG_INFO("SkyRenderer: loading HDR panorama from '{}'...", hdrPath);

    CreateCubemapImage(device, allocator, kFaceSize);
    DispatchEquirectConversion(device, allocator, queue, queueFamily, hdrPath);
    CreateSampler(device);

    LOG_INFO("SkyRenderer: cubemap ready (loaded from file).");
}

void SkyRenderer::DispatchEquirectConversion(VkDevice device, VmaAllocator allocator,
                                              VkQueue queue, uint32_t queueFamily,
                                              const std::string& hdrPath)
{
    // Load equirect panorama (hdr/jpg/png/exr — ImageLoader handles sRGB
    // decode for LDR sources and always returns linear float RGBA).
    auto hdrImage = ImageLoader::Load(hdrPath);

    // Upload equirect image to GPU staging buffer, then to a VkImage
    VkDeviceSize imageSize = hdrImage.width * hdrImage.height * 4 * sizeof(float);

    Buffer staging;
    staging.Create(allocator, imageSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_MEMORY_USAGE_CPU_ONLY);
    void* mapped = staging.Map(allocator);
    std::memcpy(mapped, hdrImage.pixels.data(), imageSize);
    staging.Unmap(allocator);

    // Create equirect texture
    VkImageCreateInfo eqImgInfo{};
    eqImgInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    eqImgInfo.imageType = VK_IMAGE_TYPE_2D;
    eqImgInfo.format = VK_FORMAT_R32G32B32A32_SFLOAT;
    eqImgInfo.extent = {static_cast<uint32_t>(hdrImage.width), static_cast<uint32_t>(hdrImage.height), 1};
    eqImgInfo.mipLevels = 1;
    eqImgInfo.arrayLayers = 1;
    eqImgInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    eqImgInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    eqImgInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;

    VmaAllocationCreateInfo eqAllocInfo{};
    eqAllocInfo.usage = VMA_MEMORY_USAGE_GPU_ONLY;

    VkImage eqImage = VK_NULL_HANDLE;
    VmaAllocation eqAlloc = VK_NULL_HANDLE;
    VK_CHECK(vmaCreateImage(allocator, &eqImgInfo, &eqAllocInfo, &eqImage, &eqAlloc, nullptr));

    VkImageViewCreateInfo eqViewInfo{};
    eqViewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    eqViewInfo.image = eqImage;
    eqViewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    eqViewInfo.format = VK_FORMAT_R32G32B32A32_SFLOAT;
    eqViewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    eqViewInfo.subresourceRange.levelCount = 1;
    eqViewInfo.subresourceRange.layerCount = 1;

    VkImageView eqView = VK_NULL_HANDLE;
    VK_CHECK(vkCreateImageView(device, &eqViewInfo, nullptr, &eqView));

    // Pipeline: binding 0 = RWTexture2DArray, binding 1 = Texture2D + sampler (combined)
    ComputePass eqPass;
    eqPass.Create(device, nullptr, "Shaders/FlatSpace/EquirectToCube.spv", 1);

    // Descriptor pool
    const std::array<VkDescriptorPoolSize, 2> poolSizes = {{
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1},
    }};
    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.maxSets = 1;
    poolInfo.poolSizeCount = 2;
    poolInfo.pPoolSizes = poolSizes.data();

    VkDescriptorPool pool = VK_NULL_HANDLE;
    VK_CHECK(vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool));

    // Allocate DS
    const VkDescriptorSetLayout dsLayout = eqPass.SetLayout(0);
    VkDescriptorSetAllocateInfo dsAllocInfo{};
    dsAllocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    dsAllocInfo.descriptorPool = pool;
    dsAllocInfo.descriptorSetCount = 1;
    dsAllocInfo.pSetLayouts = &dsLayout;

    VkDescriptorSet ds = VK_NULL_HANDLE;
    VK_CHECK(vkAllocateDescriptorSets(device, &dsAllocInfo, &ds));

    // Create a sampler for the equirect texture
    VkSamplerCreateInfo samplerInfo{};
    samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    samplerInfo.magFilter = VK_FILTER_LINEAR;
    samplerInfo.minFilter = VK_FILTER_LINEAR;
    samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;

    VkSampler eqSampler = VK_NULL_HANDLE;
    VK_CHECK(vkCreateSampler(device, &samplerInfo, nullptr, &eqSampler));

    // Write DS
    VkDescriptorImageInfo cubemapImgInfo{};
    cubemapImgInfo.imageView = m_cubemapViewArray;
    cubemapImgInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    VkDescriptorImageInfo eqImgDescInfo{};
    eqImgDescInfo.imageView = eqView;
    eqImgDescInfo.sampler = eqSampler;
    eqImgDescInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    std::array<VkWriteDescriptorSet, 2> writes{};
    writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].dstSet = ds;
    writes[0].dstBinding = 0;
    writes[0].descriptorCount = 1;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    writes[0].pImageInfo = &cubemapImgInfo;
    writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet = ds;
    writes[1].dstBinding = 1;
    writes[1].descriptorCount = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[1].pImageInfo = &eqImgDescInfo;
    vkUpdateDescriptorSets(device, 2, writes.data(), 0, nullptr);

    // Record and submit command buffer
    OneShot shot = BeginOneShot(device, queue, queueFamily);
    VkCommandBuffer cmd = shot.cmd;

    // Transition equirect image: UNDEFINED -> TRANSFER_DST
    VkImageMemoryBarrier eqBarrier{};
    eqBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    eqBarrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    eqBarrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    eqBarrier.image = eqImage;
    eqBarrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    eqBarrier.subresourceRange.levelCount = 1;
    eqBarrier.subresourceRange.layerCount = 1;
    eqBarrier.srcAccessMask = 0;
    eqBarrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &eqBarrier);

    // Copy staging buffer to equirect image
    VkBufferImageCopy region{};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {static_cast<uint32_t>(hdrImage.width), static_cast<uint32_t>(hdrImage.height), 1};
    vkCmdCopyBufferToImage(cmd, staging.GetBuffer(), eqImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    // Transition equirect: TRANSFER_DST -> SHADER_READ_ONLY
    eqBarrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    eqBarrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    eqBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    eqBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &eqBarrier);

    // Transition cubemap: UNDEFINED -> GENERAL
    VkImageMemoryBarrier cubeBarrier{};
    cubeBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    cubeBarrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    cubeBarrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    cubeBarrier.image = m_cubemapImage;
    cubeBarrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    cubeBarrier.subresourceRange.levelCount = 1;
    cubeBarrier.subresourceRange.layerCount = 6;
    cubeBarrier.srcAccessMask = 0;
    cubeBarrier.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &cubeBarrier);

    // Dispatch per face
    uint32_t groups = (kFaceSize + 7) / 8;
    eqPass.Bind(cmd, &ds, 1);

    for (uint32_t face = 0; face < 6; face++)
    {
        struct { uint32_t faceSize, faceIndex; } pc = { kFaceSize, face };
        eqPass.Push(cmd, pc);
        vkCmdDispatch(cmd, groups, groups, 1);
    }

    // Build the mip chain and leave every level SHADER_READ_ONLY for sampling.
    RecordMipChain(cmd, VK_IMAGE_LAYOUT_GENERAL);

    EndOneShot(shot);     // logs if the GPU work failed

    eqPass.Destroy(device);
    vkDestroyDescriptorPool(device, pool, nullptr);
    vkDestroySampler(device, eqSampler, nullptr);
    vkDestroyImageView(device, eqView, nullptr);
    vmaDestroyImage(allocator, eqImage, eqAlloc);
    staging.Destroy(allocator);
}

void SkyRenderer::InitFromCubeFaces(VkDevice device, VmaAllocator allocator,
                                    VkQueue queue, uint32_t queueFamily,
                                    const std::array<std::string, 6>& facePaths)
{
    LOG_INFO("SkyRenderer: loading 6-face cubemap...");

    // Load all 6 faces up front: a bad path fails before any GPU resources
    // are touched, and every face's resolution gets checked against the first.
    std::array<HdrImage, 6> faces;
    for (int i = 0; i < 6; i++)
    {
        faces[i] = ImageLoader::Load(facePaths[i]);
        if (i > 0 && (faces[i].width != faces[0].width || faces[i].height != faces[0].height))
            throw std::runtime_error("SkyRenderer: all 6 cube faces must be the same resolution");
    }
    if (faces[0].width != faces[0].height)
        throw std::runtime_error("SkyRenderer: cube faces must be square");

    const uint32_t faceSize = static_cast<uint32_t>(faces[0].width);

    std::array<std::vector<float>, 6> faceRGBA;
    for (int i = 0; i < 6; i++)
        faceRGBA[i] = std::move(faces[i].pixels);

    CreateCubemapImage(device, allocator, faceSize);
    UploadCubeFaces(device, allocator, queue, queueFamily, faceRGBA, faceSize);
    CreateSampler(device);

    LOG_INFO("SkyRenderer: cubemap ready (loaded from 6 faces, {}x{}).", faceSize, faceSize);
}

namespace {
// Copy a square cell out of a merged-cubemap image into a cell*cell*4 linear-
// RGBA face buffer, applying an optional 90-degree-multiple clockwise rotation.
// (col,row) is the cell position; cell is the cell edge in source pixels.
std::vector<float> ExtractCubeCell(const HdrImage& img, int col, int row,
                                   int cell, int rotateCW)
{
    std::vector<float> face(static_cast<size_t>(cell) * cell * 4);
    const int ox = col * cell, oy = row * cell;
    const int rot = ((rotateCW % 4) + 4) % 4;
    for (int y = 0; y < cell; ++y)
        for (int x = 0; x < cell; ++x)
        {
            int sx = x, sy = y;
            if      (rot == 1) { sx = y;            sy = cell - 1 - x; } // 90 CW
            else if (rot == 2) { sx = cell - 1 - x; sy = cell - 1 - y; } // 180
            else if (rot == 3) { sx = cell - 1 - y; sy = x;            } // 270 CW
            const float* s = &img.pixels[(static_cast<size_t>(oy + sy) * img.width + (ox + sx)) * 4];
            float*       d = &face[(static_cast<size_t>(y) * cell + x) * 4];
            d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = s[3];
        }
    return face;
}
} // namespace

void SkyRenderer::InitFromMergedCube(VkDevice device, VmaAllocator allocator,
                                     VkQueue queue, uint32_t queueFamily,
                                     const std::string& path)
{
    LOG_INFO("SkyRenderer: loading merged cubemap...");
    HdrImage img = ImageLoader::Load(path);
    const int w = img.width, h = img.height;
    if (w <= 0 || h <= 0)
        throw std::runtime_error("SkyRenderer: merged cubemap image is empty");

    const double ar = static_cast<double>(w) / static_cast<double>(h);
    auto approxEq = [](double a, double b) { double d = a - b; if (d < 0) d = -d; return d < 0.02 * b; };

    // For each face index [+X,-X,+Y,-Y,+Z,-Z]: source cell (col,row) and a
    // 90-degree CW rotation. These follow the common unfolded-cube cross / strip
    // / grid conventions; if a face comes out rotated or swapped for a specific
    // asset, this table is the single place to adjust.
    int cols = 0, rows = 0;
    struct Cell { int col, row, rot; };
    std::array<Cell, 6> map{};

    if (approxEq(ar, 6.0))              // horizontal 6x1 strip
    {
        cols = 6; rows = 1;
        for (int i = 0; i < 6; ++i) map[i] = {i, 0, 0};
    }
    else if (approxEq(ar, 1.0 / 6.0))   // vertical 1x6 strip
    {
        cols = 1; rows = 6;
        for (int i = 0; i < 6; ++i) map[i] = {0, i, 0};
    }
    else if (approxEq(ar, 4.0 / 3.0))   // horizontal cross
    {
        cols = 4; rows = 3;
        map[0] = {2,1,0}; map[1] = {0,1,0}; map[2] = {1,0,0};
        map[3] = {1,2,0}; map[4] = {1,1,0}; map[5] = {3,1,0};
    }
    else if (approxEq(ar, 3.0 / 4.0))   // vertical cross (back face rotated 180)
    {
        cols = 3; rows = 4;
        map[0] = {2,1,0}; map[1] = {0,1,0}; map[2] = {1,0,0};
        map[3] = {1,2,0}; map[4] = {1,1,0}; map[5] = {1,3,2};
    }
    else if (approxEq(ar, 3.0 / 2.0))   // 3x2 grid, row-major
    {
        cols = 3; rows = 2;
        map[0] = {0,0,0}; map[1] = {1,0,0}; map[2] = {2,0,0};
        map[3] = {0,1,0}; map[4] = {1,1,0}; map[5] = {2,1,0};
    }
    else if (approxEq(ar, 2.0 / 3.0))   // 2x3 grid, row-major
    {
        cols = 2; rows = 3;
        map[0] = {0,0,0}; map[1] = {1,0,0}; map[2] = {0,1,0};
        map[3] = {1,1,0}; map[4] = {0,2,0}; map[5] = {1,2,0};
    }
    else
        throw std::runtime_error("SkyRenderer: unrecognized merged cubemap aspect ratio "
                                 "(expected 4:3, 3:4, 6:1, 1:6, 3:2, or 2:3)");

    const int cell = w / cols;
    if (cell <= 0 || cell != h / rows)
        throw std::runtime_error("SkyRenderer: merged cubemap cells are not square");

    std::array<std::vector<float>, 6> faceRGBA;
    for (int i = 0; i < 6; ++i)
        faceRGBA[i] = ExtractCubeCell(img, map[i].col, map[i].row, cell, map[i].rot);

    CreateCubemapImage(device, allocator, static_cast<uint32_t>(cell));
    UploadCubeFaces(device, allocator, queue, queueFamily, faceRGBA, static_cast<uint32_t>(cell));
    CreateSampler(device);

    LOG_INFO("SkyRenderer: cubemap ready (merged {}x{} -> 6 faces of {}x{}).", w, h, cell, cell);
}

void SkyRenderer::UploadCubeFaces(VkDevice device, VmaAllocator allocator,
                                  VkQueue queue, uint32_t queueFamily,
                                  const std::array<std::vector<float>, 6>& faceRGBA,
                                  uint32_t faceSize)
{
    // The cubemap image is B10G11R11_UFLOAT_PACK32, 4 bytes per texel: pack on the host.
    // (This used to upload RGBA16F data, 8 bytes per texel, into that image, which read
    // the first half of the buffer as garbage colours.)
    const size_t   texelsPerFace = static_cast<size_t>(faceSize) * faceSize;
    const VkDeviceSize totalBytes = texelsPerFace * 6 * sizeof(uint32_t);
    std::vector<uint32_t> half(texelsPerFace * 6);
    for (int face = 0; face < 6; face++)
    {
        const float* src = faceRGBA[face].data();
        uint32_t*    dst = half.data() + static_cast<size_t>(face) * texelsPerFace;
        for (size_t i = 0; i < texelsPerFace; i++)
            dst[i] = geo::PackB10G11R11(src[4 * i], src[4 * i + 1], src[4 * i + 2]);
    }

    Buffer staging;
    staging.Create(allocator, totalBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_MEMORY_USAGE_CPU_ONLY);
    void* mapped = staging.Map(allocator);
    std::memcpy(mapped, half.data(), totalBytes);
    staging.Unmap(allocator);

    OneShot shot = BeginOneShot(device, queue, queueFamily);
    VkCommandBuffer cmd = shot.cmd;

    VkImageMemoryBarrier toDst{};
    toDst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toDst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    toDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toDst.image = m_cubemapImage;
    toDst.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    toDst.subresourceRange.levelCount = 1;
    toDst.subresourceRange.layerCount = 6;
    toDst.srcAccessMask = 0;
    toDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &toDst);

    // layerCount > 1 with a packed source buffer copies `layerCount`
    // consecutive layers from consecutive faceSize*faceSize-texel blocks —
    // exactly the layout `half` was packed in above, so one copy does all 6.
    VkBufferImageCopy region{};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 6;
    region.imageExtent = {faceSize, faceSize, 1};
    vkCmdCopyBufferToImage(cmd, staging.GetBuffer(), m_cubemapImage,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    // Build the mip chain and leave every level SHADER_READ_ONLY for sampling.
    RecordMipChain(cmd, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

    EndOneShot(shot);     // logs if the GPU work failed

    staging.Destroy(allocator);
}

} // namespace bhr
