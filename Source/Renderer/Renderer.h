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
#include "Scene/CameraData.h"

#include <vk_mem_alloc.h>
#include <functional>
#include <string>
#include <vector>

namespace bhr {

class Window;
class SkyRenderer;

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

    void Init(Window& window, SkyRenderer& sky, const InitOptions& options = {});
    void Shutdown();

    bool BeginFrame();
    void DispatchSky(const CameraData& camData);
    // The point lens DispatchSky bends the sky with: the hole relative to the camera
    // and its mass, in the same units. mass <= 0 = none (a plain sky).
    void SetSkyLens(float hx, float hy, float hz, float mass) { m_skyLens[0] = hx; m_skyLens[1] = hy; m_skyLens[2] = hz; m_skyLens[3] = mass; }
    // The unresolved hole's light (disk, star) as a point at the lens: flux in
    // radiance x steradians, spread over a Gaussian of sigma radians. sigma <= 0 = none.
    void SetSkyPoint(float r, float g, float b, float sigma) { m_skyPoint[0] = r; m_skyPoint[1] = g; m_skyPoint[2] = b; m_skyPoint[3] = sigma; }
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

    // Write the current HDR storage image to OpenEXR — linear, untonemapped,
    // no gamma encode (the "clean export" contract). EXR is the
    // only capture format this renderer writes; external tools (LensFlare,
    // FilmGrain, or anything else) extract whatever 8-bit/display-encoded
    // form they need from the raw linear data themselves. If `recordComposite`
    // is set, it is recorded into the storage image (compute write, GENERAL
    // layout) immediately before readback, so callers can pick which
    // composite (e.g. the beauty/color channel) ends up in the file without
    // disturbing whatever the live frame was last showing. Blocks (device
    // idle) — for interactive capture, not per-frame.
    bool SaveExr(const std::string& path, const std::string& metadata = "",
                 const std::function<void(VkCommandBuffer)>& recordComposite = nullptr);

    // Re-points the SkyTrace compute pass's cubemap/sampler descriptor (set 1)
    // at `sky`'s current GPU resources. Call after the SkyRenderer is
    // reloaded at runtime (e.g. the ImGui skybox panel) — InitSkyPipeline
    // writes this once at startup, but a runtime sky swap needs it rewritten
    // against the new cubemap view/sampler the same way. Does not touch
    // SparseRenderer/TileRenderer's own copies of this descriptor — callers
    // refresh those separately (e.g. by re-running their Resize()).
    void RefreshSkyDescriptor(SkyRenderer& sky);
    // The black hole parameter buffer the sky pass reads (the physical starfield settings).
    void SetSkyBlackHoleBuffer(VkBuffer buffer, VkDeviceSize size);

    // Save several composited variants of the same converged frame in one go.
    // `recordComposite(cmd, i)` must record a compute pass that writes the storage
    // image for channel `i` (e.g. the tonemap with a given debug view). All
    // channels are recorded into a single command buffer and read back after one
    // device-idle, so the geodesic trace is never repeated and the sync cost is
    // paid once. `paths[i]` is the linear EXR written for channel i. Blocks
    // (device idle).
    bool SaveCompositeChannels(const std::vector<std::string>& paths,
                               const std::string& metadata,
                               const std::function<void(VkCommandBuffer, int)>& recordComposite);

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
    VkExtent2D       GetSwapchainExtent() const { return m_swapchain.GetExtent(); }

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
    VkImageView      GetCurrentImageView() const { return m_swapchain.GetImageView(m_imageIndex); }

    // Shared compute render target — the final HDR output that BlitToSwapchain
    // reads from. External passes (SparseRenderer) write into this.
    VkImage          GetStorageImage() const     { return m_storageImage.GetImage(); }
    VkImageView      GetStorageImageView() const { return m_storageImage.GetView(); }

    DescriptorAllocator& GetDescriptorAllocator() { return m_descriptorAllocator; }
    PipelineCache&       GetPipelineCache()       { return m_pipelineCache; }
    // The device-wide handles in one value, for creating passes (Renderer/GpuCtx.h).
    GpuCtx               Gpu() { return {GetDevice(), GetPhysicalDevice(), m_allocator, &m_descriptorAllocator, &m_pipelineCache}; }
    GpuTimestamps&       GetTimestampsMut()       { return m_timestamps; }

    const GpuTimestamps& GetTimestamps() const { return m_timestamps; }

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

private:
    void InitSkyPipeline(SkyRenderer& sky);
    void ShutdownSkyPipeline();
    // Destroy and recreate m_storageImage at the current swapchain extent,
    // then update the sky descriptor set binding 1 to the new view.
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

    void TransitionImage(VkCommandBuffer cmd, VkImage image,
                         VkImageLayout oldLayout, VkImageLayout newLayout,
                         VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                         VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess);

    // Shared by SaveExr/SaveCompositeChannels: optionally record a composite
    // into the storage image, then copy it to a host-visible buffer as
    // packed RGBA16F. Blocks (device idle).
    std::vector<uint16_t> ReadbackStorageImageRGBA16F(
        uint32_t& outWidth, uint32_t& outHeight,
        const std::function<void(VkCommandBuffer)>& recordComposite = nullptr);

    Window*          m_window = nullptr;
    VulkanContext    m_context;
    Device           m_device;
    Swapchain        m_swapchain;
    FrameResources   m_frameResources;
    DescriptorAllocator m_descriptorAllocator;
    PipelineCache    m_pipelineCache;
    GpuTimestamps    m_timestamps;
    float            m_skyLens[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float            m_skyPoint[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    VmaAllocator     m_allocator = VK_NULL_HANDLE;
    uint32_t         m_imageIndex = 0;
    bool             m_resizedThisFrame = false; // cleared each BeginFrame
    bool             m_pendingResize    = false; // deferred from EndFrame
    VkExtent2D       m_renderExtentOverride{0, 0};

    // Sky compute pass
    Image                m_storageImage;
    Buffer               m_cameraUBO;
    ComputePass          m_skyPass;                        // set 0: camera + output, set 1: cubemap
    VkDescriptorSet      m_skyDS0        = VK_NULL_HANDLE;
    VkDescriptorSet      m_skyDS1        = VK_NULL_HANDLE;
    DisplayPass          m_display;                        // preview display transform (storage image -> its own image)
};

} // namespace bhr
