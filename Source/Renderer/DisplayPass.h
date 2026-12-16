#pragma once

// Renderer/DisplayPass.h - the last pass before an 8-bit sRGB target
// (Shaders/Composite/PreviewDisplay.hlsl): one of its sources (RGBA16F storage images) ->
// the display transform (DisplayParams: exposure 2^EV + Reinhard, or a copy) and the
// output dither -> its own RGBA16F image, which is then blitted into the sRGB target (the
// swapchain, a VR eye's submit image). Out of place, so the sources stay what they are for
// everything else that reads them (post chains, the full render's seed, EXR captures and
// screenshots): never tone mapped twice, never dithered.
//
// Sources: the preview's linear HDR (ExposureReinhard); the full render's composite and the
// post chains' outputs, already display-referred (Passthrough), which go through only for
// the dither.

#include "Renderer/ComputePass.h"
#include "Renderer/DisplayParams.h"
#include "Renderer/Image.h"

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.h>

#include <cstddef>
#include <span>
#include <string>
#include <vector>

namespace bhr {

class DescriptorAllocator;
class PipelineCache;

class DisplayPass
{
public:
    static constexpr const char* kShader = "Shaders/Composite/PreviewDisplay.spv";

    // The pipeline, from `spvPath` (default: relative to the working directory). `cache` may be null.
    void Create(VkDevice device, PipelineCache* cache, const std::string& spvPath = kShader);
    // The output image (RGBA16F, `extent`) and one descriptor set per source (GENERAL-layout
    // RGBA16F storage images, at least `extent`), selected by index in Record. Call again
    // after a source is recreated; the caller makes sure the GPU no longer uses the old
    // output image or sets.
    void Bind(VkDevice device, VmaAllocator allocator, DescriptorAllocator& descriptors,
              std::span<const VkImageView> sources, VkExtent2D extent);
    void Bind(VkDevice device, VmaAllocator allocator, DescriptorAllocator& descriptors,
              VkImageView source, VkExtent2D extent)
    {
        Bind(device, allocator, descriptors, std::span<const VkImageView>(&source, 1), extent);
    }
    void Destroy(VkDevice device, VmaAllocator allocator);

    // Convert the top-left `active` rectangle of source `source`. The source's compute (or
    // transfer) writes are made visible first; the output ends in TRANSFER_SRC_OPTIMAL, ready
    // to blit (its old contents are discarded each time, so nothing has to return it to
    // another layout).
    void Record(VkCommandBuffer cmd, VkExtent2D active, const DisplayParams& params, size_t source = 0) const;

    [[nodiscard]] VkImage    GetImage() const { return m_output.GetImage(); }
    [[nodiscard]] VkExtent2D GetExtent() const { return {m_output.GetWidth(), m_output.GetHeight()}; }
    [[nodiscard]] bool       Ready() const { return !m_sets.empty() && m_output.GetImage() != VK_NULL_HANDLE; }

private:
    ComputePass                  m_pass;
    Image                        m_output;
    std::vector<VkDescriptorSet> m_sets;   // one per source; freed with their pool
};

} // namespace bhr
