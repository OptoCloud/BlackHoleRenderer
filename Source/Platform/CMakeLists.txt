add_library(Platform STATIC
    Window.cpp
    Timer.cpp
    # Monitor HDR state and luminance (DXGI + DisplayConfig on Windows, a stub elsewhere).
    DisplayInfo.cpp
    # The swapchain output mode decision (pure, tested).
    OutputMode.cpp
)
target_include_directories(Platform PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(Platform PUBLIC Utils glfw)
if(WIN32)
    target_link_libraries(Platform PRIVATE dxgi user32)
endif()
