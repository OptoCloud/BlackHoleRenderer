#pragma once

// Renderer/BloomPyramid.h - the bloom chain, once. A bright pass into half resolution,
// a chain of 2x downsamples, then tent upsamples that accumulate each coarser level into
// the next finer one; level 0 is what a composite adds to the picture.
//
// BloomPipelines are the three compute pipelines (one set per owner). A BloomPyramid is
// one image's worth of mip levels and descriptor sets: the full render has one, the VR /
// preview post has one per eye.

#include "Renderer/BloomCommon.h"
#include "Renderer/Image.h"
#include "Renderer/ComputePass.h"

#include <vulkan/vulkan.h>

namespace bhr {

class DescriptorAllocator;
class PipelineCache;

struct BloomPipelines
{
    void Create(VkDevice device, PipelineCache& cache);
    void Destroy(VkDevice device);

    // All three declare the same set (source + destination image); bright owns its layout,
    // which the pyramids allocate every set from. Their push constants differ, so each has
    // its own pipeline layout.
    ComputePass bright, down, up;
    [[nodiscard]] VkDescriptorSetLayout SetLayout() const { return bright.SetLayout(0); }
};

struct BloomParams
{
    float exposure  = 1.0f;     // linear scale applied before the threshold
    float threshold = 1.0f;
    float knee      = 0.5f;
    float scatter   = 0.85f;    // how much each coarser level adds to the finer one
};

class BloomPyramid
{
public:
    static constexpr int kLevels = bloom::kLevels;

    // Mip images for a full-resolution extent. Call again (after DestroyImages) on resize.
    void CreateImages(VkDevice device, VmaAllocator allocator, VkExtent2D full);
    void DestroyImages(VkDevice device, VmaAllocator allocator);
    // Point the descriptor sets at `source` (GENERAL layout, storage image) and at the
    // current mip images. Allocates the sets on first use; call again after a resize.
    void Bind(VkDevice device, DescriptorAllocator& descriptors, const BloomPipelines& pipes, VkImageView source);

    // Record the whole chain for the top-left `active` rectangle of the source. The source's
    // compute writes must already be visible. Ends with the result visible to compute.
    void Record(VkCommandBuffer cmd, const BloomPipelines& pipes, VkExtent2D active, const BloomParams& params);
    // Bloom off: a composite still binds level 0, which must at least be in a valid layout.
    void RecordUnused(VkCommandBuffer cmd);

    [[nodiscard]] VkImageView Level0View() const { return m_mip[0].GetView(); }

private:
    Image           m_mip[kLevels];
    VkDescriptorSet m_downDS[kLevels]   = {};   // [0] = source -> mip0 (bright pass), [i] = mip(i-1) -> mip(i)
    VkDescriptorSet m_upDS[kLevels - 1] = {};   // [i]: coarse = mip(kLevels-1-i), fine = the level below it
};

} // namespace bhr
