# ParticleLab: standalone interactive GR particle simulator.
# Same harness pattern as FlareLab: composes the Renderer's low-level Vulkan
# wrappers without the full Renderer (no 8k sky cubemap). Integrates massive particles
# on exact Kerr geodesics (Physics) and draws them with a GPU compute splat.
add_executable(ParticleLab
    ParticleLab.cpp
    ParticleSim.cpp
    ParticleGpuRenderer.cpp
    ParticleVolumeRenderer.cpp
)
target_include_directories(ParticleLab PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

# GPU renderer needs the compiled shaders next to the exe (clear/splat/tonemap).
# Compile shaders first, then mirror the build's Shaders/ dir into the output dir
# (same as the App target - all exes share the bin/<config> directory).
bhr_copy_shaders(ParticleLab)
bhr_vulkan_executable(ParticleLab)

# Renderer brings Platform (glfw), Utils (glm), Vulkan and VMA transitively.
# Physics provides the geodesic/Kerr-Schild core (Particle.h is header-only but
# the lib carries Geodesic.cpp etc.). ImGui with its glfw+vulkan bindings.
target_link_libraries(ParticleLab PRIVATE
    LabHost
    Renderer
    Platform
    Physics
    ParticleBackend
    Assets             # the PNG writer
    imgui::imgui
)
