// ParticleLab: standalone interactive GR particle simulator.
//
// Spawns massive test particles and evolves them on EXACT Kerr timelike geodesics
// (Physics/Particle.h), then draws them with a simple CPU point-splat projection.
// The dynamics are the product; the renderer is deliberately crude (a proper
// volume render of the SPH field belongs in the renderer, not in
// ParticleLab).
//
// Shares FlareLab's harness (LabHost): compose the Renderer's low-level Vulkan
// wrappers (VulkanContext/Device/Swapchain/FrameResources/Image) WITHOUT the full
// Renderer (no 8k sky cubemap), upload a CPU-filled RGBA16F image, blit, ImGui on top.

#include "Assets/ImageWriter.h"
#include "LabHost/LabHost.h"
#include "Renderer/Buffer.h"
#include "ParticleLab/ParticleSim.h"
#include "ParticleLab/ParticleGpuRenderer.h"
#include "ParticleLab/ParticleVolumeRenderer.h"
#include "ParticleBackend/CpuParticleBackend.h"
#ifdef BHR_HAVE_CUDA
#include "ParticleBackend/CudaParticleBackend.h"
#endif
#include "Utils/Half.h"   // geo::Half4, geo::ToHalf4
#include "Utils/Math.h"
#include "Utils/Log.h"

#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <vector>

using namespace bhr;
using namespace bhr::particlelab;

namespace {

class ParticleLab : public LabHost
{
public:
    void Run() { Init(); MainLoop(); Shutdown(); }

private:
    // ---- Sim + compute backends (CPU always, CUDA when compiled) ----------
    ParticleSim                         m_sim;
    particle::cpu::CpuParticleBackend   m_cpuBackend;
#ifdef BHR_HAVE_CUDA
    particle::cuda::CudaParticleBackend m_cudaBackend;
    bool                                m_cudaAvailable = false;
    bool                                m_interopReady  = false;  // zero-copy GPU render
#endif
    bool                                m_useCuda = false;

    // True when we can render straight from the CUDA-written shared buffer (no
    // per-frame state readback). Falls back to the host upload path otherwise.
    bool UseInterop() const
    {
#ifdef BHR_HAVE_CUDA
        return m_useCuda && m_cudaAvailable && m_interopReady;
#else
        return false;
#endif
    }

    SimParams           m_params;
    particle::SphParams m_sphParams;     // SPH fluid (off by default)
    bool                m_playing  = true;
    bool                m_stepOnce = false;
    double              m_dTau     = 2.0;       // proper time advanced per frame
    bool                m_simDirty = true;      // re-seed needed

    // Orbit camera (up = spin axis +z).
    float m_az = 0.7f, m_el = 0.35f, m_dist = 70.0f, m_fovDeg = 50.0f;
    float m_exposure = 1.0f, m_pointRadius = 1.4f;
    bool  m_showRings = true;
    int   m_colorMode = 0;        // 0 = by radius, 1 = by temperature (SPH internal energy)
    bool  m_gasMode   = false;    // draw particles as soft h-sized blobs (column density) instead of dots
    float m_gasScale  = 1.0f;     // blob radius in units of the particle's smoothing length
    float m_tempMax   = 0.2f;     // upper end of the temperature colour range

    int                 m_w = 0, m_h = 0;

    // GPU renderer: clear/splat/tonemap compute passes write m_storage directly.
    ParticleGpuRenderer   m_gpuRenderer;
    std::vector<GpuPoint> m_points;   // per-frame upload scratch (particles + rings)
    ParticleVolumeRenderer m_volumeRenderer;
    VolumeRenderParams m_volumeParams;
    std::vector<particle::VolumeParticle> m_volumeParticles;
    bool m_volumeMode = true;
    bool m_volumeReset = true;
    long m_pauseAfter = -1;

    void Init()
    {
        InitHost("ParticleLab — GR accretion-disk sim", 1280, 720);

        auto ext = m_swapchain.GetExtent();
        ResizeBuffers(ext.width, ext.height);

        m_gpuRenderer.Init(m_device.GetDevice(), m_allocator);
        m_gpuRenderer.SetTarget(m_storage.GetView(), ext.width, ext.height);
        m_volumeRenderer.Init(m_device.GetDevice(),m_device.GetPhysicalDevice(),m_allocator);
        m_volumeRenderer.SetTarget(m_storage.GetView(),ext.width,ext.height);

        // Headless overrides for capture/smoke runs.
        if (const char* sp = std::getenv("PARTICLELAB_SPAWN"))
        {
            int idx = std::atoi(sp);
            if (idx >= 0 && idx < static_cast<int>(Spawn::Count)) m_params.spawn = static_cast<Spawn>(idx);
        }
        if (const char* sv = std::getenv("PARTICLELAB_SPIN")) m_params.spin = std::atof(sv);
        if (const char* sc = std::getenv("PARTICLELAB_COUNT"))
            m_params.count = std::clamp(std::atoi(sc), 1, 1000000);
        if (std::getenv("PARTICLELAB_SPH")) m_sphParams.enabled = true;
        if (const char* cl = std::getenv("PARTICLELAB_COOL")) m_sphParams.coolTime = static_cast<float>(std::atof(cl));
        if (const char* tv = std::getenv("PARTICLELAB_TURB")) m_sphParams.turbAlpha = static_cast<float>(std::atof(tv));
        if (const char* uv = std::getenv("PARTICLELAB_U0"))   m_sphParams.u0 = static_cast<float>(std::atof(uv));
        if (std::getenv("PARTICLELAB_LEGACY"))   // the pre-review fluid: fixed h, no Balsara/stirring/conduction
        {
            m_sphParams.adaptiveH = false; m_sphParams.balsara = false; m_sphParams.turbAlpha = 0.0f;
            m_sphParams.condAlpha = 0.0f;  m_sphParams.localCooling = false;
            m_sphParams.alphaVisc = 1.0f;  m_sphParams.betaVisc = 2.0f;
        }
        if (const char* tm = std::getenv("PARTICLELAB_TEMP")) { m_colorMode = 1; m_tempMax = static_cast<float>(std::atof(tm)); }
        if (std::getenv("PARTICLELAB_GAS")) m_gasMode = true;
        if (const char* mode=std::getenv("PARTICLELAB_VOLUME")) m_volumeMode=std::atoi(mode)!=0;
        if (const char* grid=std::getenv("PARTICLELAB_VOLUME_GRID")) m_volumeParams.gridSize=std::clamp(std::atoi(grid),32,96);
        if (const char* b=std::getenv("PARTICLELAB_VOLUME_BOUNCES")) m_volumeParams.bounces=std::clamp(std::atoi(b),0,2);
        if (const char* e=std::getenv("PARTICLELAB_VOLUME_EMISSION")) m_volumeParams.emission=std::max(0.0f,static_cast<float>(std::atof(e)));
        if (std::getenv("PARTICLELAB_PAUSED")) m_playing=false;
        // Freeze the simulation after N frames so the volume accumulates one still snapshot.
        if (const char* pa=std::getenv("PARTICLELAB_PAUSE_AFTER")) m_pauseAfter=std::atol(pa);
        if (const char* cam = std::getenv("PARTICLELAB_CAM"))    // "azimuthRad,elevationRad,distance": fixed camera
            std::sscanf(cam, "%f,%f,%f", &m_az, &m_el, &m_dist);

        // Compute backends: CPU always available; prefer CUDA when present.
        m_cpuBackend.Init();
#ifdef BHR_HAVE_CUDA
        m_cudaAvailable = m_cudaBackend.Init();
        m_useCuda = m_cudaAvailable && !std::getenv("PARTICLELAB_CPU");   // headless CPU-path smoke tests
        if (m_cudaAvailable)
            m_interopReady = m_cudaBackend.InitInterop(m_device.GetDevice(),
                                 m_device.GetPhysicalDevice(), m_device.GetDeviceUUID());
#endif
        ApplyBackend();

        m_sim.Reset(m_params);
        m_sim.SetSph(m_sphParams);
        m_simDirty = false;
        LOG_INFO("ParticleLab initialized ({}x{}, {} particles, backend={})",
                 ext.width, ext.height, m_params.count, m_sim.BackendName());
    }

    void ApplyBackend()
    {
        // The interop path may have skipped per-frame state downloads, so refresh
        // the host snapshot from the current backend before switching — otherwise
        // the new backend would start from stale positions.
        m_sim.SyncHostState();

        particle::IParticleBackend* b = &m_cpuBackend;
#ifdef BHR_HAVE_CUDA
        if (m_useCuda && m_cudaAvailable) b = &m_cudaBackend;
#endif
        m_sim.SetBackend(b);
    }

    void ResizeBuffers(uint32_t w, uint32_t h)
    {
        m_w = static_cast<int>(w); m_h = static_cast<int>(h);   // GPU renderer owns the pixel buffers now
    }

    // ---- CPU particle renderer --------------------------------------------
    Mat4 ViewProj() const
    {
        float ce = std::cos(m_el), se = std::sin(m_el);
        Vec3 eye(m_dist * ce * std::cos(m_az), m_dist * ce * std::sin(m_az), m_dist * se);
        Mat4 view = glm::lookAt(eye, Vec3(0.0f), Vec3(0, 0, 1));   // up = spin axis +z
        float aspect = static_cast<float>(m_w) / static_cast<float>(std::max(1, m_h));
        Mat4 proj = glm::perspective(glm::radians(m_fovDeg), aspect, 0.1f, m_dist * 12.0f);
        return proj * view;
    }

    // Project a world point; returns false if behind the camera / off the depth
    // range. Fills pixel coords (may be outside the frame — Splat clamps).
    bool Project(const Mat4& vp, const Vec3& world, float& px, float& py) const
    {
        Vec4 clip = vp * Vec4(world, 1.0f);
        if (clip.w <= 1e-5f) return false;
        Vec3 ndc = Vec3(clip) / clip.w;
        if (ndc.z < 0.0f || ndc.z > 1.0f) return false;
        px = (ndc.x * 0.5f + 0.5f) * m_w;
        py = (1.0f - (ndc.y * 0.5f + 0.5f)) * m_h;   // flip y for screen
        return true;
    }

    // Per-frame render parameters (view-projection, exposure, projected horizon
    // disk). Projection/colour/tonemap live in the compute shaders now, so this is
    // a handful of scalars regardless of particle count or window size.
    void BuildParams(RenderParams& rp)
    {
        const Mat4 vp = ViewProj();
        rp.viewProj      = vp;
        rp.width         = static_cast<float>(m_w);
        rp.height        = static_cast<float>(m_h);
        rp.pointRadius   = m_gasMode ? m_gasScale * m_sphParams.h : m_pointRadius;   // gas: world blob scale * hMax
        rp.rInner        = static_cast<float>(m_params.rInner);
        rp.rOuter        = static_cast<float>(m_params.rOuter);
        rp.exposure      = m_exposure;
        rp.background    = Vec3(0.02f, 0.02f, 0.03f);
        rp.horizonCenter = Vec2(0.0f);
        rp.horizonRadius = HorizonDisk(vp, m_sim.A(), rp.horizonCenter);
        rp.colorMode     = m_colorMode + (m_gasMode ? 2 : 0);
        rp.tempMin       = 0.0f;
        rp.tempMax       = std::max(1e-4f, m_tempMax);
    }

    // Host render path only: gather world-space points (particles + ring outline
    // samples) for upload. The interop path generates these on the GPU instead.
    void BuildPoints(std::vector<GpuPoint>& pts)
    {
        pts.clear();
        pts.reserve(m_sim.Particles().size() + (m_showRings ? 1024 : 0));
        for (const auto& s : m_sim.Particles())
            pts.push_back({static_cast<float>(s.x[1]), static_cast<float>(s.x[2]), static_cast<float>(s.x[3]), GpuType::Particle});

        if (m_showRings)
        {
            // ISCO/inner + outer ring outlines in the z=0 plane (shows orientation).
            for (int e = 0; e < 2; ++e)
            {
                double rr = (e == 0) ? m_params.rInner : m_params.rOuter;
                float  ty = (e == 0) ? GpuType::RingInner : GpuType::RingOuter;
                for (int i = 0; i < 512; ++i)
                {
                    double ph = (6.283185307179586 * i) / 512.0;
                    pts.push_back({static_cast<float>(rr * std::cos(ph)), static_cast<float>(rr * std::sin(ph)), 0.0f, ty});
                }
            }
        }
    }

    // Projected horizon disk: returns the screen radius (<=0 disables the disk) and
    // fills `center`. Same math the old DrawHorizonDisk used; now handed to the
    // tonemap pass as push constants instead of zeroing pixels on the CPU.
    float HorizonDisk(const Mat4& vp, double a, Vec2& center) const
    {
        float cx, cy;
        if (!Project(vp, Vec3(0.0f), cx, cy)) return -1.0f;
        float ce = std::cos(m_el), se = std::sin(m_el);
        Vec3 eye(m_dist * ce * std::cos(m_az), m_dist * ce * std::sin(m_az), m_dist * se);
        Vec3 fwd = glm::normalize(-eye);
        Vec3 right = glm::normalize(glm::cross(fwd, Vec3(0, 0, 1)));
        double rH = physics::OuterHorizon<double>(m_params.M, a);
        float ex, ey;
        if (!Project(vp, right * static_cast<float>(rH), ex, ey)) return -1.0f;
        center = Vec2(cx, cy);
        return std::sqrt((ex - cx) * (ex - cx) + (ey - cy) * (ey - cy));
    }

    void DumpPng(const char* path)
    {
        // The storage image already holds display-ready (tonemapped, gamma) colour
        // after the GPU tonemap pass — read it back and decode RGBA16F to 8-bit.
        const uint32_t w = static_cast<uint32_t>(m_w), h = static_cast<uint32_t>(m_h);
        const VkDeviceSize bytes = static_cast<VkDeviceSize>(w) * h * 8;   // 4 halfs/pixel
        Buffer staging;
        staging.Create(m_allocator, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VMA_MEMORY_USAGE_GPU_TO_CPU);
        ImmediateSubmit([&](VkCommandBuffer cmd) {
            Transition(cmd, m_storage.GetImage(),
                       VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
            VkBufferImageCopy r{};
            r.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            r.imageSubresource.layerCount = 1;
            r.imageExtent = {w, h, 1};
            vkCmdCopyImageToBuffer(cmd, m_storage.GetImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                   staging.GetBuffer(), 1, &r);
            Transition(cmd, m_storage.GetImage(),
                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                       VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT);
        });

        const auto* src = static_cast<const geo::Half4*>(staging.Map(m_allocator));
        const std::vector<uint8_t> rgb = Half4ToRgb8(src, static_cast<size_t>(w) * h);
        staging.Unmap(m_allocator);
        staging.Destroy(m_allocator);

        if (WritePngRgb8(path, m_w, m_h, rgb.data()))
            LOG_INFO("ParticleLab: wrote {} ({}x{})", path, m_w, m_h);
        else
            LOG_ERROR("ParticleLab: failed to write {}", path);
    }

    // ---- Frame loop --------------------------------------------------------
    void MainLoop()
    {
        const char* dumpPath  = std::getenv("PARTICLELAB_DUMP");
        const char* framesEnv = std::getenv("PARTICLELAB_FRAMES");
        const long  maxFrames = framesEnv ? std::atol(framesEnv) : -1;
        long        frame = 0;

        while (!m_window->ShouldClose())
        {
            Window::PollEvents();
            if (!BeginFrame()) continue;
            if (m_pauseAfter>=0 && frame>=m_pauseAfter) m_playing=false;

            if (m_simDirty) { m_sim.Reset(m_params); m_simDirty = false; m_volumeReset=true; }

            // Interop: render straight from the CUDA-written shared buffer, so the
            // step skips the full state readback (the 72MB/frame D2H at 1M).
            bool interop = UseInterop();
            const bool simAdvanced=m_playing || m_stepOnce;
            if (simAdvanced) { m_sim.Step(m_dTau, /*downloadStates=*/!interop); m_stepOnce = false; }

            if (m_volumeMode)
            {
                VolumeRenderSource source;
#ifdef BHR_HAVE_CUDA
                if (interop)
                    source.externalBuffer=m_cudaBackend.ExtractVolumeParticles(m_frames.FrameIndex(),source.count);
#endif
                if (source.externalBuffer==VK_NULL_HANDLE)
                {
                    if (interop) m_sim.SyncHostState();
                    m_volumeParticles.clear();
                    m_volumeParticles.reserve(m_sim.Particles().size());
                    for (const auto& s:m_sim.Particles())
                        m_volumeParticles.push_back({float(s.x[1]),float(s.x[2]),float(s.x[3]),m_sphParams.mass,
                            m_sphParams.u0,m_sphParams.h,0,0});
                    source.cpuParticles=m_volumeParticles.data(); source.count=uint32_t(m_volumeParticles.size());
                }
                m_volumeParams.viewProj=ViewProj();
                m_volumeParams.camera=Vec3(m_dist*std::cos(m_el)*std::cos(m_az),m_dist*std::cos(m_el)*std::sin(m_az),m_dist*std::sin(m_el));
                m_volumeParams.horizonRadius=float(physics::OuterHorizon<double>(m_params.M,m_sim.A()));
                m_volumeParams.halfExtent=float(std::max(m_params.rOuter*1.4,m_params.rInner*1.5));
                m_volumeParams.particleMass=m_sphParams.mass;
                m_volumeParams.exposure=m_exposure;
                m_volumeRenderer.Record(m_frames.Current().commandBuffer,m_frames.FrameIndex(),source,m_volumeParams,simAdvanced||m_volumeReset);
                m_volumeReset=false;
            }
            else
            {

            // GPU render: clear + splat + tonemap straight into m_storage. No
            // per-pixel CPU work and no full-image upload.
            RenderParams rp;
            BuildParams(rp);
            RenderSource src;
#ifdef BHR_HAVE_CUDA
            if (interop)
            {
                uint32_t cnt = 0;
                uint32_t ringCount = m_showRings ? 1024u : 0u;
                VkBuffer b = m_cudaBackend.ExtractRenderPoints(m_frames.FrameIndex(),
                                 static_cast<float>(m_params.rInner), static_cast<float>(m_params.rOuter), ringCount,
                                 /*colorByTemp*/ m_colorMode == 1, /*tempTop*/ m_tempMax, cnt);
                if (b != VK_NULL_HANDLE) { src.externalBuffer = b; src.count = cnt; }
                else interop = false;   // extract failed -> fall back to host path
            }
#endif
            if (!interop)
            {
                BuildPoints(m_points);
                src.cpuPoints = m_points.data();
                src.count = static_cast<uint32_t>(m_points.size());
            }
            m_gpuRenderer.Record(m_frames.Current().commandBuffer, m_frames.FrameIndex(), src, rp);
            m_volumeReset=true;
            }

            BlitToSwapchain();
            NewImGuiFrame();
            DrawUI();
            ImGui::Render();
            RenderImGui();
            EndFrame();

            // Capture after the GPU has actually run the passes (EndFrame submitted
            // them); WaitIdle so the readback sees this frame, not the previous one.
            if (dumpPath && (maxFrames < 0 || frame + 1 >= maxFrames))
            {
                m_device.WaitIdle();
                DumpPng(dumpPath); dumpPath = nullptr;
            }

            if (maxFrames >= 0 && ++frame >= maxFrames) break;
        }
        m_device.WaitIdle();
    }

    void OnSwapchainRecreated() override
    {
        auto ext = m_swapchain.GetExtent();
        ResizeBuffers(ext.width, ext.height);
        m_gpuRenderer.SetTarget(m_storage.GetView(), ext.width, ext.height);
        m_volumeRenderer.SetTarget(m_storage.GetView(),ext.width,ext.height);
    }

    void DrawUI()
    {
        ImGui::SetNextWindowSize(ImVec2(380, 760), ImGuiCond_FirstUseEver);
        ImGui::Begin("ParticleLab");
        ImGui::Text("%.1f FPS | %d particles", ImGui::GetIO().Framerate, m_sim.Alive());
        ImGui::Text("captured %ld  escaped %ld", m_sim.Captured(), m_sim.Escaped());

        ImGui::SeparatorText("Simulation");
        bool reset = false;
        const char* spawnNames[] = {"Disk", "Ring", "Infall", "Shell", "Jet"};
        int sp = static_cast<int>(m_params.spawn);
        if (ImGui::Combo("Spawn", &sp, spawnNames, 5)) { m_params.spawn = static_cast<Spawn>(sp); reset = true; }

        // ImGui sliders are float; SimParams fields are double. Edit a float copy
        // and write back on change.
        auto sliderD = [&](const char* label, double& dst, float lo, float hi) {
            float v = static_cast<float>(dst);
            if (ImGui::SliderFloat(label, &v, lo, hi)) { dst = v; reset = true; }
        };
        auto tip = [](const char* text) { if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", text); };
        sliderD("Spin a/M",   m_params.spin,         0.0f, 0.998f);
        tip("0.998 = Thorne limit: the most an accretion disk can spin a hole up.");
        reset |= ImGui::SliderInt("Count", &m_params.count, 1000, 1000000, "%d",
                                  ImGuiSliderFlags_Logarithmic);
        sliderD("Inner r",    m_params.rInner,       1.5f, 30.0f);
        sliderD("Outer r",    m_params.rOuter,       5.0f, 60.0f);
        sliderD("Thickness",  m_params.thickness,    0.0f, 6.0f);
        sliderD("Velocity x", m_params.velocityFrac, 0.0f, 1.4f);
        tip("Fraction of the local circular speed. 1 = circular orbit; sqrt(2) ~ 1.41 = escape speed, so above that nothing stays bound.");

        ImGui::SeparatorText("SPH fluid (viscosity)");
#ifdef BHR_HAVE_CUDA
        bool sphChanged = false;
        sphChanged |= ImGui::Checkbox("Enable SPH", &m_sphParams.enabled);
        if (m_sphParams.enabled && !(m_useCuda && m_cudaAvailable))
            ImGui::TextColored(ImVec4(1, 0.6f, 0.2f, 1), "needs the CUDA backend (toggle below)");
        sphChanged |= ImGui::SliderFloat(m_sphParams.adaptiveH ? "Max smoothing h" : "Smoothing h", &m_sphParams.h, 0.3f, 5.0f);
        sphChanged |= ImGui::Checkbox("Adaptive h", &m_sphParams.adaptiveH);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("h follows the local particle spacing, so the thin dense inner disk is resolved.");
        sphChanged |= ImGui::Checkbox("Balsara switch", &m_sphParams.balsara);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Viscosity only in compression, not in pure shear. Off = everything gets ironed flat.");
        sphChanged |= ImGui::SliderFloat("Turbulence alpha", &m_sphParams.turbAlpha, 0.0f, 0.4f, "%.3f");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Random solenoidal stirring (stand-in for MRI). Turbulent speed ~ sqrt(alpha) c_s. 0 = laminar.");
        sphChanged |= ImGui::SliderFloat("Stir wavelength", &m_sphParams.turbLambda, 0.5f, 12.0f);
        sphChanged |= ImGui::SliderFloat("Heat conduction", &m_sphParams.condAlpha, 0.0f, 2.0f);
        sphChanged |= ImGui::Checkbox("Density/temp cooling", &m_sphParams.localCooling);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Dense hot gas cools faster (thermally unstable: clumps and filaments). Off = uniform cooling time.");
        sphChanged |= ImGui::SliderFloat("Init energy u0",&m_sphParams.u0, 1e-5f, 0.05f, "%.5f", ImGuiSliderFlags_Logarithmic);
        tip("Specific internal energy (c = 1). Sound speed = sqrt(gamma(gamma-1)u). At 0.05 c_s ~ 0.24c, about orbital speed: the gas is a ball, not a disk. Thin disks live around 1e-4..1e-2.");
        sphChanged |= ImGui::SliderFloat("Gamma",        &m_sphParams.gamma, 1.01f, 1.6667f, "%.4f");
        tip("Adiabatic index. 5/3 = monatomic ideal gas (the maximum for real gas), 4/3 = radiation-dominated, -> 1 = isothermal.");
        sphChanged |= ImGui::SliderFloat("Visc alpha",   &m_sphParams.alphaVisc, 0.0f, 2.0f);
        tip("Numerical shock-capturing viscosity, not a physical one. 0.5..1 is standard; above 2 it only smears the flow.");
        sphChanged |= ImGui::SliderFloat("Visc beta",    &m_sphParams.betaVisc, 0.0f, 4.0f);
        tip("High-Mach term that stops particles passing through each other. Convention: beta = 2 alpha.");
        // Cooling time: 0 = adiabatic (heat accumulates); >0 radiates u away -> the
        // disk cools and collapses toward a thin cold disk.
        sphChanged |= ImGui::SliderFloat("Cool time",    &m_sphParams.coolTime, 0.0f, 200.0f, "%.0f");
        if (m_sphParams.coolTime <= 0.0f) { ImGui::SameLine(); ImGui::TextDisabled("(adiabatic)"); }
        if (sphChanged) m_sim.SetSph(m_sphParams);
#else
        ImGui::TextDisabled("SPH requires the CUDA backend");
#endif

        ImGui::SeparatorText("Rendering");
        ImGui::Checkbox("Volumetric path tracing",&m_volumeMode);
        if (m_volumeMode)
        {
            ImGui::TextDisabled("Flat-space light transport; particles retain Kerr dynamics");
            ImGui::Text("Volume GPU: %.2f ms | %u samples",m_volumeRenderer.GpuMilliseconds(),m_volumeRenderer.AccumulatedSamples());
            ImGui::SliderFloat("Extinction",&m_volumeParams.extinction,0.001f,1.0f,"%.3f",ImGuiSliderFlags_Logarithmic);
            ImGui::SliderFloat("Thermal glow",&m_volumeParams.emission,0.0f,10.0f);
            ImGui::SliderFloat("Scattering albedo",&m_volumeParams.albedo,0.0f,1.0f);
            ImGui::SliderFloat("Light intensity",&m_volumeParams.lightIntensity,0.0f,20.0f);
            ImGui::SliderFloat("Heat range",&m_volumeParams.energyRange,1e-4f,0.2f,"%.4f",ImGuiSliderFlags_Logarithmic);
            ImGui::SliderInt("Scattering bounces",&m_volumeParams.bounces,0,2);
            int grid=m_volumeParams.gridSize;
            if (ImGui::SliderInt("Volume grid",&grid,32,96)) m_volumeParams.gridSize=(grid+7)&~7;
            bool half=m_volumeParams.resolutionDivisor==2;
            if (ImGui::Checkbox("Half-resolution rays",&half)) m_volumeParams.resolutionDivisor=half?2:1;
            ImGui::Checkbox("Spatial denoise",&m_volumeParams.denoise);
            ImGui::TextDisabled("Live: 1 path/pixel. Pause to accumulate up to 128 samples.");
        }
        const char* colorModes[] = {"Radius", "Temperature"};
        ImGui::Combo("Color by", &m_colorMode, colorModes, 2);
        if (m_colorMode == 1)
        {
            ImGui::SliderFloat("Temp range", &m_tempMax, 0.01f, 1.0f, "%.3f");
            // Temperature is only written on the CUDA interop path with SPH on; warn
            // otherwise (it would just paint a uniform cold disk).
            const bool tempOk = UseInterop() && m_sphParams.enabled;
            if (!tempOk)
                ImGui::TextColored(ImVec4(1, 0.6f, 0.2f, 1),
                                   "needs Enable SPH + CUDA (else uniform)");
        }

        ImGui::SeparatorText("Compute backend");
        ImGui::Text("Active: %s", m_sim.BackendName());
#ifdef BHR_HAVE_CUDA
        if (m_cudaAvailable)
        {
            if (ImGui::Checkbox("Use CUDA", &m_useCuda)) ApplyBackend();
        }
        else ImGui::TextDisabled("CUDA compiled in, no device");
#else
        ImGui::TextDisabled("CUDA not compiled (CPU only)");
#endif

        ImGui::SeparatorText("Integration");
        ImGui::Checkbox("Play", &m_playing); ImGui::SameLine();
        if (ImGui::Button("Step")) m_stepOnce = true; ImGui::SameLine();
        if (ImGui::Button("Reset")) reset = true;
        { float t = static_cast<float>(m_dTau); if (ImGui::SliderFloat("dt / frame (coord. time)", &t, 0.2f, 10.0f)) m_dTau = t; }

        ImGui::SeparatorText("Camera / view");
        ImGui::SliderFloat("Azimuth",   &m_az, -3.1416f, 3.1416f);
        ImGui::SliderFloat("Elevation", &m_el, -1.45f, 1.45f);
        ImGui::SliderFloat("Distance",  &m_dist, 10.0f, 200.0f);
        ImGui::SliderFloat("FOV",       &m_fovDeg, 20.0f, 90.0f);
        ImGui::SliderFloat("Exposure",  &m_exposure, 0.1f, 5.0f);
        ImGui::SliderFloat("Point size",&m_pointRadius, 0.5f, 4.0f);
        ImGui::Checkbox("Gas rendering", &m_gasMode);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Draw each particle as the smooth blob of matter SPH says it is (radius ~ its smoothing length).");
        if (m_gasMode) ImGui::SliderFloat("Blob size (x h)", &m_gasScale, 0.25f, 2.0f);
        ImGui::Checkbox("Show rings",   &m_showRings);
        ImGui::End();

        if (reset) m_simDirty = true;
    }

    void Shutdown()
    {
        m_device.WaitIdle();
        m_gpuRenderer.Shutdown();
        m_volumeRenderer.Shutdown();
        m_cpuBackend.Shutdown();
#ifdef BHR_HAVE_CUDA
        m_cudaBackend.Shutdown();
#endif
        ShutdownHost();
    }
};

} // namespace

int main()
{
    try
    {
        bhr::InitLogging();
        ParticleLab app;
        app.Run();
    }
    catch (const std::exception& e)
    {
        LOG_FATAL("ParticleLab fatal: {}", e.what());
        return 1;
    }
    return 0;
}
