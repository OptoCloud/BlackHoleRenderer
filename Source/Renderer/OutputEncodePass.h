#pragma once

// Renderer/OutputEncodePass.h - the present path of a swapchain that is deeper than 8 bits
// or HDR (Shaders/Composite/OutputEncode.hlsl). It owns:
//   - the compose image (RGBA16F, swapchain extent): the blits that would write the 8-bit
//     swapchain write here instead, the same linear display-relative values;
//   - the UI layer (the fixed UI format, 8-bit sRGB): ImGui draws into it, cleared to
//     transparent each frame, so ImGui's pipeline never depends on the swapchain format;
//   - the output image (the swapchain's bit layout: RGBA16F or A2B10G10R10) the pass writes
//     and Record copies into the swapchain image unchanged.
// The 8-bit sRGB swapchain does not use any of this: the blits and ImGui write the
// swapchain directly, as they always did.

#include "Renderer/ComputePass.h"
#include "Renderer/Image.h"

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.h>

#include <cstdint>
#include <string>

namespace bhr {

class DescriptorAllocator;
class PipelineCache;

// What the pass writes (the encodings of Post/PostDisplayEncode.hlsli).
enum class OutputEncoding : uint32_t
{
    Srgb  = 0,   // 10-bit or fp16 SDR swapchain
    ScRgb = 1,   // fp16, 1.0 = 80 nits
    Hdr10 = 2,   // 10-bit PQ, BT.2020
};

struct OutputEncodeParams
{
    OutputEncoding encoding   = OutputEncoding::Srgb;
    float          sceneWhite = 80.0f;   // nits of paper white (HDR encodings)
    float          uiWhite    = 80.0f;   // nits of UI white (HDR encodings)
};

// Owns its pipeline and images: released by reset() or the destructor, which the owner
// runs while the device lives.
class OutputEncodePass
{
public:
    OutputEncodePass() = default;
    ~OutputEncodePass() { reset(); }
    OutputEncodePass(const OutputEncodePass&)            = delete;
    OutputEncodePass& operator=(const OutputEncodePass&) = delete;

    static constexpr const char* kShader16 = "Shaders/Composite/OutputEncode.spv";
    static constexpr const char* kShader10 = "Shaders/Composite/OutputEncode10.spv";

    // The images and the pipeline for a swapchain of `swapFormat` (R16G16B16A16_SFLOAT,
    // A2B10G10R10_UNORM_PACK32 or A2R10G10B10_UNORM_PACK32) and `extent`; the UI layer in
    // `uiFormat` (an sRGB format: the pass reads it through that view). Recreates whatever
    // changed. `shaderDir` is the folder holding Composite/*.spv ("Shaders" by default).
    void Configure(VkDevice device, VmaAllocator allocator, DescriptorAllocator& descriptors, PipelineCache* cache,
                   VkFormat swapFormat, VkFormat uiFormat, VkExtent2D extent, const std::string& shaderDir = "Shaders");
    // Releases everything (no-op when empty); the device must still exist.
    void reset() noexcept;
    [[nodiscard]] bool Ready() const { return m_set != VK_NULL_HANDLE; }

    // Start of a frame's present: the compose image to TRANSFER_DST (contents discarded),
    // the UI layer cleared to transparent and left in COLOR_ATTACHMENT_OPTIMAL for ImGui.
    void BeginFrame(VkCommandBuffer cmd) const;
    // Compose image (TRANSFER_DST) + UI layer (COLOR_ATTACHMENT) -> encode -> copy into
    // `swapImage` (any layout before; COLOR_ATTACHMENT_OPTIMAL after, as the 8-bit path
    // leaves it).
    void Record(VkCommandBuffer cmd, VkImage swapImage, const OutputEncodeParams& params) const;
    // Only the encode, for the tests: as Record, but the output stays in the pass's own image
    // (TRANSFER_SRC_OPTIMAL).
    void Encode(VkCommandBuffer cmd, const OutputEncodeParams& params) const;

    [[nodiscard]] VkImage     ComposeImage() const { return m_compose.GetImage(); }
    [[nodiscard]] VkImage     UiImage() const { return m_ui.GetImage(); }
    [[nodiscard]] VkImageView UiView() const { return m_ui.GetView(); }
    [[nodiscard]] VkImage     OutputImage() const { return m_output.GetImage(); }
    [[nodiscard]] VkExtent2D  Extent() const { return m_extent; }

    // True when `format` is a swapchain format this pass can write (and the device can store
    // the matching output image).
    [[nodiscard]] static bool CanWrite(VkPhysicalDevice phys, VkFormat format);

private:
    ComputePass     m_pass;
    Image           m_compose;
    Image           m_ui;
    Image           m_output;
    VkDescriptorSet m_set        = VK_NULL_HANDLE;   // freed with its pool
    VkFormat        m_swapFormat = VK_FORMAT_UNDEFINED;
    VkExtent2D      m_extent{0, 0};
    bool            m_swapRedBlue = false;
};

} // namespace bhr
