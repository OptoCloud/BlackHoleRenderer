# ImGui side of the renderer app: backend (GLFW + Vulkan, fonts, GUI textures)
# and the shared look / small widgets (UiKit).
add_library(UI STATIC
    ImGuiBackend.cpp
    Cabin.cpp
    CabinMesh.cpp
    UiKit.cpp
    PauseMenu.cpp
)
target_include_directories(UI PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(UI PUBLIC Utils Renderer Platform Assets imgui::imgui implot::implot)
