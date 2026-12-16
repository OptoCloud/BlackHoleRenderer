#pragma once

#include "Renderer/GpuCtx.h"

#include "VulkanContext.h"
#include "Device.h"
#include "Swapchain.h"
#include "FrameResources.h"
#include "DescriptorAllocator.h"
#include "PipelineCache.h"
#include "Image.h"
#include "Buffer.h"
#include "ComputePass.h"
#include "DisplayPass.h"
#include "GpuTimestamps.h"
#include "OutputEncodePass.h"
#include "Platform/OutputMode.h"

#include <vk_mem_alloc.h>
#include <functional>
#include <string>
#include <vector>

namespace bhr {

class Window;

// Optional start-up requirements from a client that shares this Vulkan
// device (the VR compositor): extra extensions, and whether the desktop
// swapchain should wait for the monitor's refresh.
// Declared outside Renderer: GCC rejects `= {}` as a default argument for a
// nested struct with default member values.
struct RendererInitOptions
{
    std::vector<std::string>  instanceExtensions;
    Device::ExtraExtensionsFn deviceExtensions;
    bool                      vsync = true;
    // Render size, when it should differ from the window (offscreen render).
    // {0, 0} = the render follows the window size.
    VkExtent2D                renderExtent{0, 0};
    // Called once the swapchain and frame resources exist, before the first pipeline is built:
    // the start-up progress screen can present from here on.
    std::function<void()>     onReadyToPresent;
};

class Renderer
{
public:
    Renderer();
    ~Renderer();

    using InitOptions = RendererInitOptions;

    void Init(Window& window, const InitOptions& options = {});
    void Shutdown();

    bool BeginFrame();
    // The shared storage image as it is: for a picture already tone mapped there (the full
    // render's composite, a CPU grade upload).
    void BlitToSwapchain();
    // The storage image through the display pass (Composite/PreviewDisplay.hlsl) into its
    // own image, then that is blitted: the live preview's linear HDR (ExposureReinhard: as
    // the full render without bloom) or the full render's composite (Passthrough), with the
    // output dither. The storage image is left as it is.
    void PresentStorageImage(const DisplayParams& params);

    // Present arbitrary images instead of the shared storage image (the VR
    // desktop mirror). Each entry copies a source rectangle into a horizontal
    // slice [dstX0, dstX1) of the swapchain (fractions of its width, full
    // height), linearly filtered. Every source must be in
    // VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL; together the slices should cover
    // the whole swapchain image (it is not cleared first).
    struct SwapchainBlit
    {
        VkImage    image = VK_NULL_HANDLE;
        VkOffset2D srcMin{};
        VkOffset2D srcMax{};
        float      dstX0 = 0.0f;
        float      dstX1 = 1.0f;
    };
    void BlitImagesToSwapchain(const std::vector<SwapchainBlit>& blits);

    // Block until everything submitted to the graphics queue has finished.
    void WaitQueueIdle();
    // Presents a CPU-drawn RGBA image (R,G,B,A bytes) as one frame, before any pipeline exists.
    // The image is drawn at the swapchain size by `draw`. Returns false if no frame could start.
    bool PresentCpuFrame(const std::function<void(std::vector<uint32_t>&, uint32_t, uint32_t)>& draw);
    void EndFrame();

    // Compute-only frame: same frame slot / fence / command buffer as
    // BeginFrame/EndFrame, but no swapchain image is acquired or presented. Lets
    // a background render job keep tracing while the window is minimized (a
    // 0x0 window has no usable swapchain). Returns false if the slot is busy
    // with a pending resize (call again later).
    bool BeginComputeFrame();
    void EndComputeFrame();

    // The shared HDR storage image as it is, copied to host memory as packed RGBA16F halfs
    // (linear, untonemapped: the capture writes it to EXR). `outWidth`/`outHeight` get the
    // image's size. Empty if the GPU work failed. Blocks (device idle): for capture, not
    // per frame.
    std::vector<uint16_t> ReadbackStorageImageRGBA16F(uint32_t& outWidth, uint32_t& outHeight);

    // CPU post-process plumbing (CPU path). Both block (device
    // idle) — used once per convergence, not per frame.
    //   ReadbackImageRGBA16F: copy an arbitrary GENERAL-layout RGBA16F image
    //     (e.g. TileRenderer's linear hdrColor) to host as packed uint16 halfs.
    //   UploadStorageImageRGBA16F: upload host uint16 halfs into the display
    //     storage image and leave it GENERAL (so the next BlitToSwapchain
    //     presents it). Caller must keep TileRenderer from overwriting it.
    std::vector<uint16_t> ReadbackImageRGBA16F(VkImage image, uint32_t w, uint32_t h);
    // The same, after first running `render` (which leaves the image GENERAL) in the
    // same blocking submission.
    std::vector<uint16_t> RenderAndReadbackRGBA16F(VkImage image, uint32_t w, uint32_t h,
                                                   const std::function<void(VkCommandBuffer)>& render);
    // Raw 32-bit-per-pixel readback (GENERAL layout) for R32_UINT / R32_SFLOAT
    // aux images — the returned uint32 words are the raw bits (reinterpret as
    // float for R32F). Used by the multi-layer EXR capture.
    std::vector<uint32_t> ReadbackImageR32(VkImage image, uint32_t w, uint32_t h);
    // Several GENERAL-layout images of one size, copied in ONE submission with one
    // wait (the capture reads up to six). Each `dst` must hold w*h*bytesPerPixel bytes.
    struct ImageReadback { VkImage image; uint32_t bytesPerPixel; void* dst; };
    bool ReadbackImages(uint32_t w, uint32_t h, const std::vector<ImageReadback>& images);
    void UploadStorageImageRGBA16F(const uint16_t* halfRGBA, uint32_t w, uint32_t h);

    // True when swapchain + storage image were just recreated (set for one frame).
    // Check this after BeginFrame() returns false to know a resize occurred.
    bool WasResized() const { return m_resizedThisFrame; }

    VkInstance       GetInstance() const { return m_context.GetInstance(); }
    VkPhysicalDevice GetPhysicalDevice() const { return m_device.GetPhysicalDevice(); }
    VkDevice         GetDevice() const { return m_device.GetDevice(); }
    const std::array<uint8_t, VK_UUID_SIZE>& GetDeviceUUID() const { return m_device.GetDeviceUUID(); }
    VkQueue          GetGraphicsQueue() const { return m_device.GetGraphicsQueue(); }
    uint32_t         GetQueueFamily() const { return m_device.GetGraphicsQueueFamily(); }
    VkFormat         GetSwapchainFormat() const { return m_swapchain.GetFormat(); }
    VkColorSpaceKHR  GetSwapchainColorSpace() const { return m_swapchain.GetColorSpace(); }
    VkExtent2D       GetSwapchainExtent() const { return m_swapchain.GetExtent(); }
    // The format ImGui and the VR overlay panel draw in: the start-up swapchain's (8-bit
    // sRGB), fixed for the run whatever format the swapchain is recreated in later.
    VkFormat         GetUiFormat() const { return m_uiFormat; }

    // Output (Platform/OutputMode.h). The swapchain starts as 8-bit sRGB; a deeper or HDR
    // swapchain composes the frame and the UI layer through the encode pass
    // (Renderer/OutputEncodePass) at EndFrame; 8-bit sRGB keeps the direct path.
    // The pairs the window's surface lists that this renderer can present in.
    std::vector<SurfaceFormat> SurfaceFormats() const;
    // Present in `choice` from the next BeginFrame on (which recreates the swapchain and
    // returns false, without a resize). A pair that fails to build falls back to 8-bit sRGB
    // and is not tried again this run.
    void             RequestOutput(const OutputChoice& choice);
    OutputMode       GetOutputMode() const { return m_outputMode; }
    // Nits of paper white (d = 1) and of UI white, for the HDR encodings.
    void             SetOutputWhite(float paperWhiteNits, float uiWhiteNits);
    // The display's luminance for the HDR10 mastering metadata (vkSetHdrMetadataEXT, best
    // effort: a windowed compositor may ignore it); 0 = unknown.
    void             SetDisplayLuminance(float peakNits, float minNits);

    // The size everything is TRACED at: the shared storage image and every render
    // target sized from it. By default it follows the window (swapchain). With an
    // override the render is offscreen at that size, whatever the window size is,
    // and BlitToSwapchain scales it into the window as a preview. This is how a
    // 4K (or larger) still is rendered on a smaller monitor.
    VkExtent2D       GetRenderExtent() const
    {
        return (m_renderExtentOverride.width != 0 && m_renderExtentOverride.height != 0)
             ? m_renderExtentOverride : m_swapchain.GetExtent();
    }
    bool             HasRenderExtentOverride() const { return m_renderExtentOverride.width != 0; }
    // Set or clear ({0, 0}) the override. Blocks (device idle) and recreates the
    // storage image when the size changes; the caller must then re-create whatever
    // it sized from the old extent (Application::HandleResize). Returns true when
    // the render extent changed.
    bool             SetRenderExtent(VkExtent2D extent);
    VmaAllocator     GetAllocator() const { return m_allocator; }
    uint32_t         FrameIndex() const { return m_frameResources.FrameIndex(); }   // the frame slot being recorded
    VkCommandBuffer  GetCurrentCmd() const;
    // The image the GUI draws into this frame: the swapchain image, or the UI layer of a
    // deeper swapchain (format GetUiFormat in both cases).
    VkImageView      GetCurrentImageView() const
    {
        return OutputIsDeep() ? m_encode.UiView() : m_swapchain.GetImageView(m_imageIndex);
    }

    // Shared compute render target — the final HDR output that BlitToSwapchain
    // reads from. External passes (SparseRenderer) write into this.
    VkImage          GetStorageImage() const     { return m_storageImage.GetImage(); }
    VkImageView      GetStorageImageView() const { return m_storageImage.GetView(); }
    // Changes whenever the storage image is recreated (resize, render extent): a pass that
    // binds its view rebinds when this differs from the value it bound at.
    uint32_t         StorageImageGeneration() const { return m_storageGeneration; }

    DescriptorAllocator& GetDescriptorAllocator() { return m_descriptorAllocator; }
    PipelineCache&       GetPipelineCache()       { return m_pipelineCache; }
    // The device-wide handles in one value, for creating passes (Renderer/GpuCtx.h).
    GpuCtx               Gpu() { return {GetDevice(), GetPhysicalDevice(), m_allocator, &m_descriptorAllocator, &m_pipelineCache}; }
    GpuTimestamps&       GetTimestampsMut()       { return m_timestamps; }

    const GpuTimestamps& GetTimestamps() const { return m_timestamps; }

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

private:
    void InitStorageImage();   // Shutdown releases it
    // Destroy and recreate m_storageImage at the current render extent, then rebind the
    // display pass to it (and bump the generation, for the passes that write it).
    // Must only be called after vkWaitForFences (GPU not using the old image).
    void RecreateStorageImage();
    // One-shot command buffer: record, submit, wait. False if any Vulkan call failed.
    bool SubmitImmediate(const std::function<void(VkCommandBuffer)>& record);
    // A GENERAL-layout image copied to host memory, `elems` values of T per pixel; empty on failure.
    template<class T>
    std::vector<T> ReadbackImage(VkImage image, uint32_t w, uint32_t h, uint32_t elems,
                                 const std::function<void(VkCommandBuffer)>& pre);

    // Blit `src` (TRANSFER_SRC_OPTIMAL, w x h) over the whole swapchain image.
    void BlitImageToSwapchain(VkImage src, uint32_t w, uint32_t h);
    // Present targets (Present.cpp): the swapchain image, or a deep swapchain's compose image.
    bool    OutputIsDeep() const { return m_outputMode != OutputMode::Sdr8; }
    VkImage PresentImage() const;
    void    PresentTargetIn(VkCommandBuffer cmd);
    void    PresentTargetOut(VkCommandBuffer cmd);
    // Output (RendererOutput.cpp): recreate the swapchain in the wanted pair (or 8-bit sRGB
    // when it fails), then the encode pass; the encode at EndFrame.
    void    RecreateSwapchain();
    void    EncodeOutput(VkCommandBuffer cmd);
    void    ApplyHdrMetadata();

    void TransitionImage(VkCommandBuffer cmd, VkImage image,
                         VkImageLayout oldLayout, VkImageLayout newLayout,
                         VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                         VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess);

    Window*          m_window = nullptr;
    VulkanContext    m_context;
    Device           m_device;
    Swapchain        m_swapchain;
    FrameResources   m_frameResources;
    DescriptorAllocator m_descriptorAllocator;
    PipelineCache    m_pipelineCache;
    GpuTimestamps    m_timestamps;
    VmaAllocator     m_allocator = VK_NULL_HANDLE;
    uint32_t         m_imageIndex = 0;
    bool             m_resizedThisFrame = false; // cleared each BeginFrame
    bool             m_pendingResize    = false; // deferred from EndFrame
    VkExtent2D       m_renderExtentOverride{0, 0};

    Image                m_storageImage;                   // the shared HDR target
    uint32_t             m_storageGeneration = 0;          // bumped when m_storageImage is recreated
    DisplayPass          m_display;                        // preview display transform (storage image -> its own image)

    OutputEncodePass     m_encode;                         // deeper / HDR swapchains only
    OutputMode           m_outputMode     = OutputMode::Sdr8;   // of the current swapchain
    VkSurfaceFormatKHR   m_wantSurface    = Swapchain::kSdr8;
    bool                 m_pendingOutput  = false;          // RequestOutput, applied at BeginFrame
    bool                 m_deepFailed     = false;          // a deeper pair failed to build: 8-bit for the run
    VkFormat             m_uiFormat       = VK_FORMAT_B8G8R8A8_SRGB;
    float                m_paperWhiteNits = 80.0f;
    float                m_uiWhiteNits    = 80.0f;
    float                m_peakNits       = 0.0f;
    float                m_minNits        = 0.0f;
};

} // namespace bhr
