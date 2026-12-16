# FlareLab — standalone interactive lens-flare iteration tool. Composes the
# Renderer's low-level Vulkan wrappers (VulkanContext/Device/Swapchain/
# FrameResources/Image/Buffer — pulled from the Renderer lib WITHOUT constructing
# the full Renderer, so its 8k-per-face sky cubemap is never allocated) plus the shared
# PostProcessCore grade via the CPU backend. Synthetic HDR scenes only; no file IO.
add_executable(FlareLab
    FlareLab.cpp
    FlareScene.cpp
)
target_include_directories(FlareLab PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
bhr_vulkan_executable(FlareLab)

# Renderer brings Platform (glfw), Utils (glm), Vulkan, VMA and OpenEXR
# transitively (all PUBLIC). We add the post-process backend and ImGui (with its
# glfw+vulkan bindings) explicitly. The full Renderer object file is not
# referenced, so the linker never pulls in the sky pipeline.
target_link_libraries(FlareLab PRIVATE
    LabHost
    Renderer
    Platform
    PostProcessBackend
    Assets             # the PNG writer
    UI                 # BloomControls.h
    imgui::imgui
)
