# PostProcessGpu: the post-process grade as Vulkan compute passes (Shaders/Post/*.hlsl),
# the same per-pixel source as the CPU backend. Live desktop preview, VR
# and PostProcessor --gpu (HeadlessGpuPost: its own device, no window).

add_library(PostProcessGpu STATIC
    GpuPostChain.cpp
    LensKernelCache.cpp
    HeadlessGpuPost.cpp
)
target_include_directories(PostProcessGpu PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(PostProcessGpu PUBLIC Renderer PostProcessBackend)
