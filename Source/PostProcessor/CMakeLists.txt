# PostProcessor: standalone post-process CLI. Loads a linear EXR,
# runs the shared PostProcessCore grade (the CPU backend, the export reference; --gpu runs
# the GPU chain on its own headless Vulkan device) and writes a multi-layer EXR (raw +
# post). No window, no swapchain. Replaces the retired CPU LensFlare/FilmGrain tools.
add_executable(PostProcessor main.cpp)
target_include_directories(PostProcessor PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
# Assets: EXR in/out and the --png preview; nlohmann_json: --stress-from-metadata;
# PostProcessGpu: --gpu (needs Shaders/Post/*.spv next to the exe).
target_link_libraries(PostProcessor PRIVATE PostProcessBackend PostProcessGpu Assets nlohmann_json::nlohmann_json)
bhr_vulkan_executable(PostProcessor)
bhr_copy_shaders(PostProcessor)
