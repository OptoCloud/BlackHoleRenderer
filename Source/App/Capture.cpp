// Window and capture: borderless full screen (F11) and the quick screenshot.

#include "Application.h"
#include "Assets/ExrWriter.h"
#include "App/Ui/UiHelpers.h"
#include "Utils/Log.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace bhr {

void Application::ToggleFullscreen()
{
    if (RenderLocked() || m_vr.IsActive())
    {
        ShowToast(m_vr.IsActive() ? "Full screen is not available in VR" : "Full screen cannot change while the render is locked", 3.0);
        return;
    }
    GLFWwindow* win = m_window.GetHandle();
    if (!m_pacing.fullscreen)
    {
        glfwGetWindowPos(win, &m_pacing.windowedRect[0], &m_pacing.windowedRect[1]);
        glfwGetWindowSize(win, &m_pacing.windowedRect[2], &m_pacing.windowedRect[3]);
        // The monitor the window is mostly on.
        int count = 0;
        GLFWmonitor** mons = glfwGetMonitors(&count);
        GLFWmonitor* best = glfwGetPrimaryMonitor();
        long bestArea = -1;
        for (int i = 0; i < count; ++i)
        {
            int mx = 0, my = 0;
            glfwGetMonitorPos(mons[i], &mx, &my);
            const GLFWvidmode* vm = glfwGetVideoMode(mons[i]);
            if (!vm) continue;
            const long ox = std::max(0, std::min(m_pacing.windowedRect[0] + m_pacing.windowedRect[2], mx + vm->width) - std::max(m_pacing.windowedRect[0], mx));
            const long oy = std::max(0, std::min(m_pacing.windowedRect[1] + m_pacing.windowedRect[3], my + vm->height) - std::max(m_pacing.windowedRect[1], my));
            if (ox * oy > bestArea) { bestArea = ox * oy; best = mons[i]; }
        }
        const GLFWvidmode* mode = best ? glfwGetVideoMode(best) : nullptr;
        if (!mode) return;
        int mx = 0, my = 0;
        glfwGetMonitorPos(best, &mx, &my);
        glfwSetWindowAttrib(win, GLFW_DECORATED, GLFW_FALSE);
        glfwSetWindowMonitor(win, nullptr, mx, my, mode->width, mode->height, GLFW_DONT_CARE);
        m_pacing.fullscreen = true;
    }
    else
    {
        glfwSetWindowAttrib(win, GLFW_DECORATED, GLFW_TRUE);
        glfwSetWindowMonitor(win, nullptr, m_pacing.windowedRect[0], m_pacing.windowedRect[1], m_pacing.windowedRect[2], m_pacing.windowedRect[3], GLFW_DONT_CARE);
        // Getting the frame back makes Windows pick a size of its own; state ours again.
        glfwSetWindowSize(win, m_pacing.windowedRect[2], m_pacing.windowedRect[3]);
        glfwSetWindowPos(win, m_pacing.windowedRect[0], m_pacing.windowedRect[1]);
        m_pacing.fullscreen = false;
    }
}

// The picture on screen: the GPU post chain's image when one is shown, else the display image.
bool Application::SaveShownView(const std::string& path, const std::string& metadata)
{
    if (m_live.shownPost == nullptr)
        return m_renderer.SaveExr(path, metadata);
    const auto ext = m_renderer.GetRenderExtent();
    const std::vector<uint16_t> px = m_renderer.ReadbackImageRGBA16F(m_live.shownPost->GetOutputImage(), ext.width, ext.height);
    std::vector<ExrLayer> layers;
    layers.push_back({"", ExrLayer::Format::RGBA16F, px.data()});
    return !px.empty() && WriteMultiLayerExr(path, ext.width, ext.height, layers, metadata);
}

// Fast screenshot: the picture on screen now (the realtime preview, with its post FX
// when they are on; or the full render as far as it has got), as a linear EXR.
void Application::QuickScreenshot()
{
    const auto ext = m_renderer.GetRenderExtent();
    const std::string path = ResolveOutPath("", "screenshots", "_view.exr");
    EnsureParentDir(path);
    const bool ok = SaveShownView(path, BuildScreenshotMetadata());
    ShowToast(ok ? "Saved " + path : "Could not write " + path, 3.5);
    if (ok) LOG_INFO("Screenshot: {}", path);
    else    LOG_ERROR("Screenshot failed: {}", path);
}

} // namespace bhr
