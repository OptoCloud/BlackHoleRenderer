# PostProcessor: standalone post-process CLI. Loads a linear EXR,
# runs the shared PostProcessCore grade (the CPU backend, the export reference; --gpu runs
# the GPU chain on its own headless Vulkan device) and writes the graded picture to a display
# file (Assets/ImageWrite) and/or the input EXR carried through. No window, no swapchain.
# Replaces the retired CPU LensFlare/FilmGrain tools.

# The command line (CLI11), a library of its own so the tests can parse with it.
add_library(PostProcessorCli STATIC CommandLine.cpp)
target_include_directories(PostProcessorCli PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(PostProcessorCli PUBLIC PostProcessBackend Assets PRIVATE CLI11::CLI11)

add_executable(PostProcessor main.cpp PictureOutput.cpp)
target_include_directories(PostProcessor PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
# Assets: EXR in/out and the --png preview; nlohmann_json: --stress-from-metadata;
# PostProcessGpu: --gpu (needs Shaders/Post/*.spv next to the exe).
target_link_libraries(PostProcessor PRIVATE PostProcessorCli PostProcessBackend PostProcessGpu Assets nlohmann_json::nlohmann_json)
bhr_vulkan_executable(PostProcessor)
bhr_copy_shaders(PostProcessor)
