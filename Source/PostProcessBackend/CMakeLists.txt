# PostProcessBackend: runs the shared PostProcessCore on CPU threads. Used by the app,
# FlareLab, the PostProcessor CLI and the tests. Vulkan-free: it works on plain Half4
# buffers it owns, with the half<->float helpers in Utils/Half.h. No Physics link.

add_library(PostProcessBackend STATIC
    CpuPostProcessBackend.cpp
    ../PostProcessCore/LensFlareModel.cpp
    ../PostProcessCore/FlareEmitters.cpp
    ../PostProcessCore/LensCrack.cpp
    ../PostProcessCore/LensBloom.cpp
    ../PostProcessCore/PostSettingsJson.cpp
    ../PostProcessCore/PostEffects.cpp
    ../PostProcessCore/PostFrameBuilders.cpp
    ../PostProcessCore/PostFramePlan.cpp
    ../PostProcessCore/Vhs.cpp
)
# The per-pixel effects are one source shared with the GPU chain: Shaders/Post/PostShared.hlsli
# (PostProcessCore/PostKernels.h includes it).
target_include_directories(PostProcessBackend PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/.. ${PROJECT_SOURCE_DIR}/Shaders)
target_link_libraries(PostProcessBackend PUBLIC Utils Threads::Threads nlohmann_json::nlohmann_json)

