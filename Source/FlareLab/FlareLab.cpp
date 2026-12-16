// FlareLab — standalone interactive lens-flare iteration tool.
//
// Why this exists: tuning
// flare against the full black-hole renderer is slow — you must converge a
// geodesic trace before you see a grade. FlareLab branches flare testing into
// its own program: it generates a synthetic linear-HDR test scene on the CPU
// (point grid / offscreen sun / extended disk / plume / multi-light / ramp,
// see FlareScene), runs the SHARED PostProcessCore grade via the CPU backend,
// and presents it live with an ImGui panel of every flare/aperture/bloom knob.
// Edit a slider -> re-grade -> blit. Instant iteration, no renderer in the loop.
//
// It deliberately does NOT use the full Renderer (whose Init bakes an 8192-per-face
// sky cubemap, ~2.1 GB VRAM with mips, pointless here). Instead it composes the
// same low-level wrappers the Renderer is built from (VulkanContext / Device /
// Swapchain / FrameResources / Image, through LabHost), so the frame mechanics match the proven
// path exactly, minus the sky pipeline. The flare math is the same shared code
// the in-app renderer and the PostProcessor CLI use — FlareLab is just a third
// front-end onto PostProcessCore.

#include "Assets/ImageWriter.h"
#include "LabHost/LabHost.h"
#include "UI/BloomControls.h"
#include "Renderer/Buffer.h"
#include "PostProcessBackend/CpuPostProcessBackend.h"
#include "PostProcessCore/PostFrameBuilders.h"
#include "PostProcessCore/PostKernels.h"
#include "FlareLab/FlareScene.h"
#include "Utils/Log.h"

#include <imgui.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <vector>

using namespace bhr;
using namespace bhr::post;
using namespace bhr::flarelab;

namespace {

class FlareLab : public LabHost
{
public:
    void Run()
    {
        Init();
        MainLoop();
        Shutdown();
    }

private:
    // ---- Flare state --------------------------------------------------------
    CpuPostProcessBackend   m_post;
    PostProcessSettings     m_settings;
    SceneType               m_scene = SceneType::PointGrid;
    SceneParams             m_sceneParams;
    std::vector<SceneLight> m_sceneLights;
    bool                    m_feedExplicitLights = true;
    bool                    m_sceneDirty = true;   // regenerate the HDR input buffer
    bool                    m_dirty      = true;   // re-grade + upload

    void Init()
    {
        InitHost("FlareLab — lens-flare iteration", 1280, 720);

        auto ext = m_swapchain.GetExtent();
        m_post.Init(ext.width, ext.height);

        // Headless capture can pick the starting scene by index (FlareScene
        // SceneType order); the interactive UI overrides it anyway.
        if (const char* sc = std::getenv("FLARELAB_SCENE"))
        {
            int idx = std::atoi(sc);
            if (idx >= 0 && idx < static_cast<int>(SceneType::Count)) m_scene = static_cast<SceneType>(idx);
        }

        // Lab-friendly defaults: flare on so it shows immediately.
        m_settings.flareEnable = true;
        m_settings.gamma       = 1.0f;   // sRGB swapchain does the display encode (2.2 here = double gamma)
        m_settings.tonemap     = TonemapOperator::ACES;

        LOG_INFO("FlareLab initialized ({}x{})", ext.width, ext.height);
    }

    // Regenerate the scene (if needed), run the shared grade, upload to the
    // display image. Called when something changed; leaves the image GENERAL.
    void RegradeAndUpload()
    {
        const uint32_t w = m_post.Width(), h = m_post.Height();
        if (m_sceneDirty)
        {
            GenerateScene(m_scene, m_sceneParams, static_cast<int>(w), static_cast<int>(h), m_post.InputBuffer(), m_sceneLights);
            m_sceneDirty = false;
        }

        // Merge the scene's discrete sources into the flare emitter list (or not).
        m_settings.flareLightCount = 0;
        if (m_feedExplicitLights)
            for (const SceneLight& L : m_sceneLights)
            {
                if (m_settings.flareLightCount >= kMaxFlareLights) break;
                int i = m_settings.flareLightCount++;
                m_settings.flareLightUV[i]    = L.uv;
                m_settings.flareLightColor[i] = L.color;
            }

        m_post.Apply(m_settings);

        // Upload the graded RGBA16F result into the GENERAL-layout display image.
        const VkDeviceSize bytes = static_cast<VkDeviceSize>(w) * h * 8;
        Buffer staging;
        staging.Create(m_allocator, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_MEMORY_USAGE_CPU_ONLY);
        std::memcpy(staging.Map(m_allocator), m_post.OutputBuffer(), bytes);
        staging.Unmap(m_allocator);

        ImmediateSubmit([&](VkCommandBuffer cmd) {
            Transition(cmd, m_storage.GetImage(),
                       VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
            VkBufferImageCopy r{};
            r.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            r.imageSubresource.layerCount = 1;
            r.imageExtent = {w, h, 1};
            vkCmdCopyBufferToImage(cmd, staging.GetBuffer(), m_storage.GetImage(),
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
            Transition(cmd, m_storage.GetImage(),
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                       VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT);
        });
        staging.Destroy(m_allocator);
    }

    // Display-referred (already tone-mapped + gamma-encoded) RGBA16F output ->
    // 8-bit PNG. Used by the headless smoke path (FLARELAB_DUMP) so the tool
    // produces a verifiable artifact without an interactive window.
    void DumpOutputPng(const char* path)
    {
        const int w = static_cast<int>(m_post.Width()), h = static_cast<int>(m_post.Height());
        if (WriteHalf4Png(path, w, h, m_post.OutputBuffer()))
            LOG_INFO("FlareLab: wrote {} ({}x{})", path, w, h);
        else
            LOG_ERROR("FlareLab: failed to write {}", path);
    }

    // ---- Frame loop ---------------------------------------------------------
    void MainLoop()
    {
        // Headless smoke / artifact path: run a bounded number of frames and/or
        // dump the graded scene to a PNG, then exit. Lets the tool be exercised
        // (and visually checked) without a human at the window.
        const char* dumpPath   = std::getenv("FLARELAB_DUMP");
        const char* framesEnv  = std::getenv("FLARELAB_FRAMES");
        const long  maxFrames  = framesEnv ? std::atol(framesEnv) : -1;
        long        frame      = 0;

        while (!m_window->ShouldClose())
        {
            Window::PollEvents();
            if (!BeginFrame())   // returns false on resize/out-of-date
                continue;

            if (m_dirty)
            {
                RegradeAndUpload();
                m_dirty = false;
                if (dumpPath) { DumpOutputPng(dumpPath); dumpPath = nullptr; }
            }

            BlitToSwapchain();

            NewImGuiFrame();
            DrawUI();
            ImGui::Render();
            RenderImGui();

            EndFrame();

            if (maxFrames >= 0 && ++frame >= maxFrames)
                break;
        }
        m_device.WaitIdle();
    }

    void OnSwapchainRecreated() override
    {
        auto ext = m_swapchain.GetExtent();
        m_post.Resize(ext.width, ext.height);
        m_sceneDirty = true;
        m_dirty      = true;
    }

    // ---- UI -----------------------------------------------------------------
    void DrawUI()
    {
        PostProcessSettings& s = m_settings;
        bool sceneCh = false, postCh = false;

        ImGui::SetNextWindowSize(ImVec2(380, 720), ImGuiCond_FirstUseEver);
        ImGui::Begin("FlareLab");

        ImGui::Text("%.1f FPS  |  %ux%u", ImGui::GetIO().Framerate, m_post.Width(), m_post.Height());

        ImGui::SeparatorText("Test scene");
        if (ImGui::BeginCombo("Scene", SceneName(m_scene)))
        {
            for (int i = 0; i < static_cast<int>(SceneType::Count); ++i)
            {
                bool sel = (static_cast<int>(m_scene) == i);
                if (ImGui::Selectable(SceneName(static_cast<SceneType>(i)), sel)) { m_scene = static_cast<SceneType>(i); sceneCh = true; }
            }
            ImGui::EndCombo();
        }
        sceneCh |= ImGui::SliderFloat("Source intensity", &m_sceneParams.intensity, 1.0f, 200.0f, "%.1f");
        sceneCh |= ImGui::SliderFloat2("Source UV",       &m_sceneParams.sourceUV.x, 0.0f, 1.0f);
        sceneCh |= ImGui::SliderFloat("Background",       &m_sceneParams.bgLevel, 0.0f, 0.5f);
        postCh  |= ImGui::Checkbox("Feed scene's explicit lights to flare", &m_feedExplicitLights);

        ImGui::SeparatorText("Tone map / exposure");
        postCh |= ImGui::SliderFloat("Exposure EV", &s.exposureEV, -4.0f, 4.0f);
        postCh |= ImGui::SliderFloat("Gamma",       &s.gamma,       1.0f, 3.0f);
        const char* tmNames[] = {"None", "Reinhard", "ACES", "AgX"};
        int tm = static_cast<int>(s.tonemap);
        if (ImGui::Combo("Tonemap", &tm, tmNames, 4)) { s.tonemap = (TonemapOperator)tm; postCh = true; }

        ImGui::SeparatorText("Bloom");
        postCh |= bhr::ui::BloomControls(s);
        ImGui::SeparatorText("Lens");
        postCh |= bhr::ui::LensDirtControls(s);

        ImGui::SeparatorText("Lens flare");
        postCh |= ImGui::Checkbox   ("Flare",           &s.flareEnable);
        postCh |= ImGui::SliderFloat("Flare intensity", &s.flareIntensity, 0.0f, 1.0f);
        postCh |= ImGui::SliderInt  ("Blades",          &s.apertureBlades,    0, 16);
        postCh |= ImGui::SliderFloat("Rotation",        &s.apertureRotation, -3.1416f, 3.1416f);
        postCh |= ImGui::SliderFloat("Roundness",       &s.apertureRoundness, 0.0f, 1.0f);
        postCh |= ImGui::SliderFloat("Blade curvature", &s.apertureCurvature, 0.0f, 1.0f);
        postCh |= ImGui::Checkbox   ("Diffraction",     &s.diffractionEnable);
        postCh |= ImGui::SliderFloat("Streak size",     &s.diffractionScale,    0.05f, 1.5f);
        postCh |= ImGui::SliderFloat("Streak strength", &s.diffractionStrength, 0.0f, 4.0f);
        postCh |= ImGui::Checkbox   ("Ghosts",          &s.ghostsEnable);
        postCh |= bhr::ui::GhostSourceControl(s);
        postCh |= ImGui::SliderFloat("Ghost strength",  &s.ghostStrength,   0.0f, 2.0f);
        postCh |= ImGui::SliderFloat("Coating tint",    &s.ghostDispersion, 0.0f, 2.0f);
        postCh |= ImGui::SliderFloat("Anamorphic streak", &s.anamorphicStreak, 0.0f, 4.0f);
        postCh |= ImGui::SliderFloat("Streak length",   &s.streakLength,    0.05f, 2.0f);
        postCh |= ImGui::Checkbox   ("Auto point sources", &s.autoSourcesEnable);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Off: flares come only from the explicit point lights. On: also detect unresolved (<=2 px) point sources; extended light never flares.");
        postCh |= ImGui::SliderFloat("Source threshold",&s.sourceThreshold, 0.0f, 20.0f);
        postCh |= ImGui::SliderInt  ("Auto sources",    &s.maxAutoSources,  0, kMaxFlareEmitters);

        ImGui::SeparatorText("Film grain");
        postCh |= ImGui::Checkbox   ("Grain",       &s.grainEnable);
        postCh |= ImGui::SliderFloat("Grain str",   &s.grainStrength, 0.0f, 0.3f);

        ImGui::SeparatorText("Camera");
        postCh |= bhr::ui::CameraRealismControls(s);

        ImGui::End();

        if (sceneCh) { m_sceneDirty = true; m_dirty = true; }
        if (postCh)  { m_dirty = true; }
    }

    void Shutdown()
    {
        m_device.WaitIdle();
        m_post.Shutdown();
        ShutdownHost();
    }
};

} // namespace

int main()
{
    try
    {
        bhr::InitLogging();
        FlareLab app;
        app.Run();
    }
    catch (const std::exception& e)
    {
        LOG_FATAL("FlareLab fatal: {}", e.what());
        return 1;
    }
    return 0;
}
