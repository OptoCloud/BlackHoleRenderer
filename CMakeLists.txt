cmake_minimum_required(VERSION 3.25)
project(BlackHoleRenderer VERSION 1.0.0 LANGUAGES CXX)   # a release tag must match (release.yml)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# CUDA is optional and only used by ParticleLab's SPH particle backend (which falls back
# to CPU threads). The renderer traces geodesics in HLSL only, and post-processing runs
# on the CPU.
include(CheckLanguage)
check_language(CUDA)
if(CMAKE_CUDA_COMPILER)
    enable_language(CUDA)
    set(CMAKE_CUDA_STANDARD 20)
    set(CMAKE_CUDA_STANDARD_REQUIRED ON)
    find_package(CUDAToolkit REQUIRED)
    # Shared BHR_HD code calls constexpr __host__ STL helpers (std::min/max/fmax)
    # and uses capturing lambdas inside host/device functions. Allow both for all
    # CUDA TUs rather than per-target.
    string(APPEND CMAKE_CUDA_FLAGS " --expt-relaxed-constexpr --expt-extended-lambda")
    # KNOWN ISSUE (CUDA 13.3 + VS18/MSVC 14.51): nvcc's device frontend can ICE on
    # Debug builds of the CUDA targets; build them --config Release.
    set(BHR_HAVE_CUDA ON)
else()
    message(STATUS "No CUDA compiler found: ParticleLab uses its CPU path.")
    set(BHR_HAVE_CUDA OFF)
endif()

# Output directories
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

# Use system Vulkan (not vcpkg's debug loader which crashes with system ICDs)
set(CMAKE_FIND_PACKAGE_PREFER_CONFIG OFF)
find_package(Vulkan REQUIRED MODULE)
set(CMAKE_FIND_PACKAGE_PREFER_CONFIG ON)

# On Windows the OS-specific external-memory/semaphore extension names
# (VK_KHR_EXTERNAL_*_WIN32_EXTENSION_NAME) and Win32 handle types live in
# vulkan_win32.h, which <vulkan/vulkan.h> only pulls in when this platform
# macro is set. Needed by Renderer (Device.cpp) and ParticleLab's CUDA interop (ParticleBackend).
if(WIN32)
    # VK_USE_PLATFORM_WIN32_KHR pulls in <windows.h> (via vulkan.h), which defines
    # min()/max() macros that clobber std::min/std::max (C2589). NOMINMAX disables
    # them; WIN32_LEAN_AND_MEAN trims the rest of the heavy Win32 surface.
    add_compile_definitions(VK_USE_PLATFORM_WIN32_KHR NOMINMAX WIN32_LEAN_AND_MEAN)
endif()
find_package(glfw3 REQUIRED)
find_package(glm REQUIRED)
find_package(imgui CONFIG REQUIRED)
find_package(implot CONFIG REQUIRED)
find_package(VulkanMemoryAllocator CONFIG REQUIRED)
find_package(vk-bootstrap CONFIG REQUIRED)
find_package(unofficial-spirv-reflect CONFIG REQUIRED)
find_package(fmt CONFIG REQUIRED)   # text formatting (replaces the printf family)
find_package(spdlog REQUIRED)
find_package(nlohmann_json REQUIRED)
find_package(GTest REQUIRED)
find_package(OpenEXR CONFIG REQUIRED)
find_package(Threads REQUIRED)

option(BHR_SIMD "Use Highway CPU dispatch for bulk pixel conversions" ON)
option(BHR_TERRAIN_SIMD "Dispatch continental terrain noise to Highway CPU targets" OFF)
if(BHR_SIMD OR BHR_TERRAIN_SIMD)
    find_package(hwy CONFIG REQUIRED)
endif()

# Keep target-specific code in its own TU. No global CPU flags or fused
# operations: scalar terrain and image cache results must remain portable.
function(bhr_highway_source target source)
    target_link_libraries(${target} PRIVATE hwy::hwy)
    set_source_files_properties("${source}" PROPERTIES
        COMPILE_DEFINITIONS "HWY_TARGET_INCLUDE=\"${target}/${source}\""
        COMPILE_OPTIONS "$<IF:$<CXX_COMPILER_ID:MSVC>,/fp:precise,-ffp-contract=off>")
endfunction()
find_package(Stb REQUIRED)   # stb_image / stb_image_write headers (Assets)
find_package(CLI11 CONFIG REQUIRED)   # command-line parsing (header-only; .cpp files only)
# nativefiledialog-extended (native file dialogs, used by the App's sky panel).
# Optional: when absent (e.g. it couldn't be vcpkg-built on this host), the App's
# native dialogs are unavailable but the rest of the tree — FlareLab, the
# PostProcessor CLI, the tests — still configures and builds. A stub alias keeps
# the App target's link line valid at configure time (it only fails if you try to
# build the App itself without nfd).
find_package(nfd CONFIG QUIET)
if(NOT nfd_FOUND)
    message(WARNING "nfd (nativefiledialog-extended) not found — App native file dialogs disabled; FlareLab/PostProcessor/tests unaffected.")
    add_library(bhr_nfd_stub INTERFACE)
    add_library(nfd::nfd ALIAS bhr_nfd_stub)
endif()
# tinygltf is header-only via vcpkg (found in Source/Assets)


# Optimized pure-render build: compile out the debug / aux-channel outputs
# (step count, closest-r, ssaa count, escape dir, hit mask) on the host side.
option(BHR_NO_DEBUG_LAYERS "Compile out debug/aux-channel computation (optimized render build)" OFF)
if(BHR_NO_DEBUG_LAYERS)
    add_compile_definitions(BHR_NO_DEBUG_LAYERS)
    message(STATUS "BHR_NO_DEBUG_LAYERS=ON — debug/aux channels compiled out")
endif()

# Shader compilation (optional — requires DXC)
include(cmake/CompileShaders.cmake)
# Shared target helpers (Vulkan loader, rpath, shader copy)
include(cmake/BhrTargets.cmake)

# Source modules (order matters for dependencies)
add_subdirectory(Source/Utils)
add_subdirectory(Source/Physics)
add_subdirectory(Source/Universe)
add_subdirectory(Source/Sky)
add_subdirectory(Source/Atmosphere)
add_subdirectory(Source/Platform)
add_subdirectory(Source/Renderer)
add_subdirectory(Source/View)
add_subdirectory(Source/Assets)
add_subdirectory(Source/FlatSpace)
# PostProcessBackend: the shared PostProcessCore grade on a CPU thread pool (the
# CUDA post-process backend was removed). Used by the app's "Post FX" grade, FlareLab,
# the PostProcessor CLI and the tests. PostProcessGpu runs the same grade (one source,
# Shaders/Post/PostShared.hlsli) as compute passes for the live preview and the VR eyes.
add_subdirectory(Source/PostProcessBackend)
add_subdirectory(Source/PostProcessGpu)
# ParticleBackend — CPU/CUDA massive-particle stepping (shared BHR_HD core),
# mirroring the post-process backend. Used by ParticleLab.
add_subdirectory(Source/ParticleBackend)
add_subdirectory(Source/BlackHole)
add_subdirectory(Source/Trace)
add_subdirectory(Source/Progressive)
add_subdirectory(Source/UI)
# VR: SteamVR (OpenVR) headset support + a simulated headset for testing.
add_subdirectory(Source/VR)
# Source/LOD removed: the Boyer-Lindquist LOD path was retired in the move to
# Kerr-Schild.
add_subdirectory(Source/App)
# PostProcessor — standalone post-process CLI over the shared PostProcessCore
# (the other front-end besides the in-app renderer).
add_subdirectory(Source/PostProcessor)
# FlareLab — standalone interactive lens-flare iteration tool (synthetic HDR
# scenes + the shared PostProcessCore grade, live ImGui controls). A third
# PostProcessCore front-end, branched off so flare can be tuned without the
# geodesic renderer in the loop.
add_subdirectory(Source/LabHost)
add_subdirectory(Source/FlareLab)
# ParticleLab: standalone interactive GR particle simulator.
add_subdirectory(Source/ParticleLab)
add_subdirectory(Source/Tools)

# Install rules and release packages (cpack)
include(cmake/Packaging.cmake)

# Tests
enable_testing()
add_subdirectory(Tests)
