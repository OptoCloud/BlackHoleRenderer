#pragma once

// Renderer/DisplayPass.h - the preview's display transform (Shaders/Composite/PreviewDisplay.hlsl):
// a linear HDR storage image -> exposure 2^EV + Reinhard -> its own RGBA16F image, which is
// then blitted into an sRGB target (the swapchain, a VR eye's submit image). Out of place, so
// the HDR image stays linear for everything else that reads it (post chains, the full
// render's seed, EXR captures) and a held preview is not tone mapped twice.
//
// The full render does not use it: its composite (Composite/Tonemap.hlsl) already writes the
// tone-mapped picture, with bloom. A live post chain does not either: it grades on its own.

#include "Renderer/ComputePass.h"
#include "Renderer/Image.h"

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.h>

#include <string>

namespace bhr {

class DescriptorAllocator;
class PipelineCache;

class DisplayPass
{
public:
    static constexpr const char* kShader = "Shaders/Composite/PreviewDisplay.spv";

    // The pipeline, from `spvPath` (default: relative to the working directory). `cache` may be null.
    void Create(VkDevice device, PipelineCache* cache, const std::string& spvPath = kShader);
    // The output image (RGBA16F, extent of the source) and the descriptor set pointing at
    // `source` (a GENERAL-layout RGBA16F storage image) and it. Call again after the source
    // is recreated; the caller makes sure the GPU no longer uses the old output image.
    void Bind(VkDevice device, VmaAllocator allocator, DescriptorAllocator& descriptors,
              VkImageView source, VkExtent2D extent);
    void Destroy(VkDevice device, VmaAllocator allocator);

    // Convert the top-left `active` rectangle. The source's compute (or transfer) writes are
    // made visible first; the output ends in TRANSFER_SRC_OPTIMAL, ready to blit (its old
    // contents are discarded each time, so nothing has to return it to another layout).
    void Record(VkCommandBuffer cmd, VkExtent2D active, float exposureEV) const;

    [[nodiscard]] VkImage    GetImage() const { return m_output.GetImage(); }
    [[nodiscard]] VkExtent2D GetExtent() const { return {m_output.GetWidth(), m_output.GetHeight()}; }
    [[nodiscard]] bool       Ready() const { return m_set != VK_NULL_HANDLE && m_output.GetImage() != VK_NULL_HANDLE; }

private:
    ComputePass     m_pass;
    Image           m_output;
    VkDescriptorSet m_set = VK_NULL_HANDLE;
};

} // namespace bhr
