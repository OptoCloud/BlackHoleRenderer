find_program(DXC_EXECUTABLE dxc HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin")

if(NOT DXC_EXECUTABLE)
    message(WARNING "DXC not found â€” shader compilation disabled. Install the Vulkan SDK or set VULKAN_SDK.")
    return()
endif()

message(STATUS "Found DXC: ${DXC_EXECUTABLE}")

set(SHADER_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Shaders")
set(SHADER_OUTPUT_DIR "${CMAKE_BINARY_DIR}/Shaders")

# Include dependencies come from DXC itself: a first run with -MF writes the shader's
# #include list as a depfile (DXC then writes no SPIR-V) and the second run compiles. So an
# edit to an included header (GeodesicKS.hlsl, Post/PostBloom.hlsli, ...) rebuilds exactly
# the entry points that include it, also when an #include line is added or removed.

function(compile_hlsl SOURCE_FILE ENTRY_POINT)
    cmake_path(RELATIVE_PATH SOURCE_FILE BASE_DIRECTORY "${SHADER_SOURCE_DIR}" OUTPUT_VARIABLE REL_PATH)
    cmake_path(REPLACE_EXTENSION REL_PATH LAST_ONLY ".spv" OUTPUT_VARIABLE SPV_REL)
    set(OUTPUT_FILE "${SHADER_OUTPUT_DIR}/${SPV_REL}")

    get_filename_component(OUTPUT_DIR "${OUTPUT_FILE}" DIRECTORY)
    file(MAKE_DIRECTORY "${OUTPUT_DIR}")

    set(profile cs_6_6)
    if(SOURCE_FILE MATCHES "[.]vert[.]hlsl$")
        set(profile vs_6_6)
    elseif(SOURCE_FILE MATCHES "[.]frag[.]hlsl$")
        set(profile ps_6_6)
    endif()
    set(DXC_FLAGS
        -T ${profile}
        -E ${ENTRY_POINT}
        -spirv
        -fspv-target-env=vulkan1.3
        -fvk-use-dx-layout
        -I "${SHADER_SOURCE_DIR}"
        -Fo "${OUTPUT_FILE}"
    )

    # Only a single-config Debug build drops optimisation. RelWithDebInfo used to as well,
    # which ran the fp64 integrator unoptimised and made any timing from such a build
    # meaningless. Multi-config generators (Visual Studio) ignore CMAKE_BUILD_TYPE and
    # always get -O3: the .spv files are shared by every configuration.
    if(NOT CMAKE_CONFIGURATION_TYPES AND CMAKE_BUILD_TYPE STREQUAL "Debug")
        list(APPEND DXC_FLAGS -Zi -Od)
    else()
        list(APPEND DXC_FLAGS -O3)
    endif()

    # Outside the Shaders output folder, which is copied next to the programs.
    set(DEP_FILE "${CMAKE_BINARY_DIR}/ShaderDeps/${SPV_REL}.d")
    get_filename_component(DEP_DIR "${DEP_FILE}" DIRECTORY)
    file(MAKE_DIRECTORY "${DEP_DIR}")
    add_custom_command(
        OUTPUT "${OUTPUT_FILE}"
        COMMAND ${DXC_EXECUTABLE} ${DXC_FLAGS} -MF "${DEP_FILE}" "${SOURCE_FILE}"
        COMMAND ${DXC_EXECUTABLE} ${DXC_FLAGS} "${SOURCE_FILE}"
        DEPENDS "${SOURCE_FILE}"
        DEPFILE "${DEP_FILE}"
        COMMENT "Compiling HLSL: ${REL_PATH}"
        VERBATIM
    )

    set(ALL_SPIRV_OUTPUTS ${ALL_SPIRV_OUTPUTS} "${OUTPUT_FILE}" PARENT_SCOPE)
endfunction()

# Entry-point shaders: one .spv each, entry point main. Add a file by adding a line.
set(BHR_SHADERS
    Composite/Cabin.vert.hlsl
    Composite/Cabin.frag.hlsl
    Planet/Tree.vert.hlsl
    Planet/Tree.frag.hlsl
    Planet/Grove.vert.hlsl
    Planet/Grove.frag.hlsl
    Planet/Canopy.vert.hlsl
    Planet/Canopy.frag.hlsl
    Planet/Crown.vert.hlsl
    Planet/Crown.frag.hlsl
    Planet/CrownResolve.hlsl
    Planet/Terrain.vert.hlsl
    Planet/Terrain.frag.hlsl
    # Sky passes
    FlatSpace/SkyBackground.hlsl
    FlatSpace/StarGen.hlsl
    FlatSpace/SkyPostProcess.hlsl
    FlatSpace/SkyTrace.hlsl
    FlatSpace/EquirectToCube.hlsl
    # Progressive preview; SparseTransportF32 is the single-precision build of the same tracer (preview, VR)
    Progressive/GenerateSamples.hlsl
    Progressive/FixupIndirect.hlsl
    Progressive/SparseTransport.hlsl
    Progressive/SparseTransportF32.hlsl
    Progressive/Reconstruct.hlsl
    # ParticleLab
    ParticleLab/ParticleClear.hlsl
    ParticleLab/ParticleSplat.hlsl
    ParticleLab/ParticleTonemap.hlsl
    ParticleLab/VolumeClear.hlsl
    ParticleLab/VolumeDeposit.hlsl
    ParticleLab/VolumeResolve.hlsl
    ParticleLab/VolumeTrace.hlsl
    ParticleLab/VolumeComposite.hlsl
    # Full render and composite (debug views, and the plain view when post FX is off)
    BlackHole/TileTransport.hlsl
    BlackHole/AnalyticShadow.hlsl
    Composite/Tonemap.hlsl
    Composite/BloomDownsample.hlsl
    Composite/BloomDown.hlsl
    Composite/BloomUpsample.hlsl
    # Preview and VR eye display transform with post FX off (exposure + Reinhard, out of place)
    Composite/PreviewDisplay.hlsl
    # The encode into a 10-bit, fp16 or HDR swapchain (UI layer composed at paper white)
    Composite/OutputEncode.hlsl
    Composite/OutputEncode10.hlsl
    # The post-process grade on the GPU (Source/PostProcessGpu), shared source Post/PostShared.hlsli
    Post/PostOptics.hlsl
    Post/PostSmear.hlsl
    Post/PostHits.hlsl
    Post/PostBloomBright.hlsl
    Post/PostBloomDown.hlsl
    Post/PostBloomUp.hlsl
    Post/PostLensLoad.hlsl
    Post/PostFft.hlsl
    Post/PostFftMul.hlsl
    Post/PostLensStore.hlsl
    Post/PostFlare.hlsl
    Post/PostComposite.hlsl
    Post/PostLink.hlsl
    Post/PostVhs.hlsl
    # GPU test harness kernels (Tests/TestGpuShaders.cpp), fp64 and fp32
    Tests/ShaderTests.hlsl
    Tests/ShaderTestsF32.hlsl
    # StarfieldSky cost by part (Tests/TestGpuSkyCost.cpp)
    Tests/SkyCostFull.hlsl
    Tests/SkyCostNoNear.hlsl
    Tests/SkyCostNoWalk.hlsl
    Tests/SkyCostWalk.hlsl
    Tests/SkyCostNoLattice.hlsl
    Tests/SkyCostMarch.hlsl
    Tests/SkyCostEmpty.hlsl
    # The 8-bit display pass as it was before the HDR headroom (Tests/TestGpuDisplay.cpp)
    Tests/PreviewDisplayGolden.hlsl
)
set(ALL_SPIRV_OUTPUTS "")
foreach(shader IN LISTS BHR_SHADERS)
    compile_hlsl("${SHADER_SOURCE_DIR}/${shader}" "main")
endforeach()

add_custom_target(Shaders ALL DEPENDS ${ALL_SPIRV_OUTPUTS})

# One writer for all programs, including incremental builds without a link.
# Keep the manifest separate from the output tree: removed shaders may still
# be present there from an earlier build.
set(shader_manifest "${CMAKE_BINARY_DIR}/ShaderDeps/outputs.txt")
list(JOIN ALL_SPIRV_OUTPUTS "\n" manifest_text)
file(CONFIGURE OUTPUT "${shader_manifest}" CONTENT "@manifest_text@" @ONLY)
set(shader_runtime "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
if(CMAKE_CONFIGURATION_TYPES)
    string(APPEND shader_runtime "/$<CONFIG>")
endif()
add_custom_target(ShadersCopy ALL
    COMMAND "${CMAKE_COMMAND}" "-Dmanifest=${shader_manifest}" "-Dsource=${SHADER_OUTPUT_DIR}"
            "-Ddest=${shader_runtime}/Shaders" -P "${CMAKE_CURRENT_LIST_DIR}/StageShaders.cmake"
    COMMENT "Staging compiled shaders"
    VERBATIM)
add_dependencies(ShadersCopy Shaders)
