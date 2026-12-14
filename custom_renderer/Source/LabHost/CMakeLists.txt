# LabHost: the window + Vulkan + ImGui harness shared by the standalone labs (FlareLab,
# ParticleLab). Composes the Renderer's low-level wrappers without the full Renderer.
add_library(LabHost STATIC
    LabHost.cpp
)
target_include_directories(LabHost PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(LabHost PUBLIC Renderer Platform imgui::imgui)
