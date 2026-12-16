#pragma once

#include <cstdint>
#include <functional>
#include <string>

struct GLFWwindow;

namespace bhr {

struct WindowCreateInfo
{
    uint32_t    width  = 1920;
    uint32_t    height = 1080;
    std::string title  = "BlackHole Renderer";
    bool        vsync  = true;
    // false: the window is created hidden, unfocused, and never shown (headless render jobs).
    // Vulkan still gets a surface and renders offscreen.
    bool        visible = true;
};

class Window
{
public:
    explicit Window(const WindowCreateInfo& info);
    ~Window();

    [[nodiscard]] bool ShouldClose() const;

    static void PollEvents();

    [[nodiscard]] GLFWwindow* GetHandle() const { return m_window; }
    // The OS window (an HWND on Windows; nullptr elsewhere), for Platform/DisplayInfo.
    [[nodiscard]] void*       NativeHandle() const;
    [[nodiscard]] uint32_t    GetWidth() const { return m_width; }
    [[nodiscard]] uint32_t    GetHeight() const { return m_height; }
    [[nodiscard]] bool        WasResized() const { return m_resized; }
    [[nodiscard]] bool        IsHidden() const { return m_hidden; }
    void        ResetResizedFlag() { m_resized = false; }

    // Called about every millisecond while the OS runs its modal loop for a window drag or
    // resize (Windows), during which PollEvents does not return. nullptr = none.
    void SetModalFrame(std::function<void()> frame) { m_modalFrame = std::move(frame); }

    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

private:
    static void FramebufferResizeCallback(GLFWwindow* window, int width, int height);

    GLFWwindow* m_window  = nullptr;
    uint32_t    m_width   = 0;
    uint32_t    m_height  = 0;
    bool        m_resized = false;
    bool        m_hidden  = false;

    std::function<void()> m_modalFrame;
    void*       m_prevWndProc = nullptr;    // GLFW's window procedure (Windows)
    bool        m_inModalFrame = false;

    friend struct WindowModalHook;
};

} // namespace bhr
