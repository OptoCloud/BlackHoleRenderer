#include "Window.h"
#include "Utils/Log.h"

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

#include <stdexcept>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#endif

namespace bhr {

#ifdef _WIN32
// Dragging or resizing a window makes Windows run a modal loop inside the event
// dispatch, so the app's loop stalls until the mouse is released. A timer during that
// loop calls the app's frame from here instead.
struct WindowModalHook
{
    static constexpr UINT_PTR kTimer = 0xB1AC;

    static LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        auto* self = static_cast<Window*>(GetPropW(hwnd, L"bhr.window"));
        if (!self)
            return DefWindowProcW(hwnd, msg, wp, lp);
        switch (msg)
        {
            case WM_ENTERSIZEMOVE:
                SetTimer(hwnd, kTimer, 1, nullptr);
                break;
            case WM_EXITSIZEMOVE:
                KillTimer(hwnd, kTimer);
                break;
            case WM_TIMER:
                if (wp == kTimer)
                {
                    if (self->m_modalFrame && !self->m_inModalFrame)
                    {
                        self->m_inModalFrame = true;
                        self->m_modalFrame();
                        self->m_inModalFrame = false;
                    }
                    return 0;
                }
                break;
            default:
                break;
        }
        return CallWindowProcW(reinterpret_cast<WNDPROC>(self->m_prevWndProc), hwnd, msg, wp, lp);
    }

    static void Install(Window* self)
    {
        HWND hwnd = glfwGetWin32Window(self->m_window);
        if (!hwnd)
            return;
        SetPropW(hwnd, L"bhr.window", self);
        self->m_prevWndProc = reinterpret_cast<void*>(
            SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&Proc)));
    }

    static void Remove(Window* self)
    {
        HWND hwnd = glfwGetWin32Window(self->m_window);
        if (!hwnd || !self->m_prevWndProc)
            return;
        SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(self->m_prevWndProc));
        RemovePropW(hwnd, L"bhr.window");
        self->m_prevWndProc = nullptr;
    }
};
#endif

Window::Window(const WindowCreateInfo& info)
    : m_width(info.width), m_height(info.height), m_hidden(!info.visible)
{
    if (!glfwInit())
        throw std::runtime_error("Failed to initialize GLFW");

    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);
    // Hidden: never mapped, never focused, so a headless job neither pops up nor steals focus.
    glfwWindowHint(GLFW_VISIBLE, info.visible ? GLFW_TRUE : GLFW_FALSE);
    glfwWindowHint(GLFW_FOCUSED, info.visible ? GLFW_TRUE : GLFW_FALSE);
    glfwWindowHint(GLFW_FOCUS_ON_SHOW, info.visible ? GLFW_TRUE : GLFW_FALSE);

    m_window = glfwCreateWindow(
        static_cast<int>(m_width),
        static_cast<int>(m_height),
        info.title.c_str(),
        nullptr, nullptr
    );

    if (!m_window)
    {
        glfwTerminate();
        throw std::runtime_error("Failed to create GLFW window");
    }

    glfwSetWindowUserPointer(m_window, this);
    glfwSetFramebufferSizeCallback(m_window, FramebufferResizeCallback);
#ifdef _WIN32
    WindowModalHook::Install(this);
#endif

    LOG_INFO("Window created: {}x{}{}", m_width, m_height, m_hidden ? " (hidden)" : "");
}

Window::~Window()
{
    if (m_window)
    {
#ifdef _WIN32
        WindowModalHook::Remove(this);
#endif
        glfwDestroyWindow(m_window);
    }
    glfwTerminate();
}

bool Window::ShouldClose() const
{
    return glfwWindowShouldClose(m_window);
}

void Window::PollEvents()
{
    glfwPollEvents();
}

void Window::FramebufferResizeCallback(GLFWwindow* window, int width, int height)
{
    auto* self = static_cast<Window*>(glfwGetWindowUserPointer(window));
    self->m_width = static_cast<uint32_t>(width);
    self->m_height = static_cast<uint32_t>(height);
    self->m_resized = true;
}

void* Window::NativeHandle() const
{
#ifdef _WIN32
    return m_window ? static_cast<void*>(glfwGetWin32Window(m_window)) : nullptr;
#else
    return nullptr;
#endif
}

} // namespace bhr
