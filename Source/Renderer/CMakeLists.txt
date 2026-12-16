add_library(Renderer STATIC
    VulkanContext.cpp
    Device.cpp
    Swapchain.cpp
    DescriptorAllocator.cpp
    PipelineCache.cpp
    BootProgress.cpp
    BootScreen.cpp
    Buffer.cpp
    Image.cpp
    ShaderModule.cpp
    SpirvReflect.cpp
    FrameResources.cpp
    Renderer.cpp
    GpuTimestamps.cpp
    VkHelpers.cpp
    BloomPyramid.cpp
    ComputePass.cpp
    DisplayPass.cpp
)
target_include_directories(Renderer PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_include_directories(Renderer PRIVATE ${Stb_INCLUDE_DIR})
# BHR_VULKAN_LIB (cmake/BhrTargets.cmake): the system loader on Linux, the SDK's elsewhere.
target_link_libraries(Renderer PUBLIC
    ${BHR_VULKAN_LIB}
    Vulkan::Headers
    GPUOpen::VulkanMemoryAllocator
    vk-bootstrap::vk-bootstrap
    unofficial::spirv-reflect
    Utils
    Platform
    Scene              # CameraData.h (the camera UBO)
    Assets
    OpenEXR::OpenEXR
)
