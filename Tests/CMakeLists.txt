include(GoogleTest)
add_executable(BlackHoleTests
    TestBlackHoleParams.cpp
    TestMath.cpp
    TestKerrSchild.cpp
    TestGeodesicKS.cpp
    TestParticle.cpp
    TestAdaptiveStep.cpp
    TestTetrad.cpp
    TestPostProcess.cpp
    TestPostEffects.cpp
    TestPostPlan.cpp
    TestSkyGen.cpp
    TestMeshBvh.cpp
    TestTimeline.cpp
    TestCamera.cpp
    TestShip.cpp
    TestFarTier.cpp
    TestModeState.cpp
    TestFrameView.cpp
    TestShipState.cpp
    TestPixelConversion.cpp
    TestChangeWatch.cpp
    TestTimelinePlayer.cpp
    TestPostState.cpp
    TestUniverseCoords.cpp
    TestUniverseTiers.cpp
    TestUniverseGenerator.cpp
    TestPlanetSystem.cpp
    TestGpuGrove.cpp
    ../Source/Tools/TerrainRaster.cpp
    TestUniverseNav.cpp
    TestUnitCosts.cpp
    TestUniverseNearStars.cpp
    TestUniverseStaleness.cpp
    TestUniverseObjectId.cpp
    TestUniverseLevelSelect.cpp
    TestUniverseActiveSet.cpp
    TestScene.cpp
    TestFlightModel.cpp
    TestUnits.cpp
    TestUserSettings.cpp
    TestExportSettings.cpp
    # App GUI helpers that need no window, and the post block of settings and scenarios.
    TestUiFormat.cpp
    # Every saved field of the params and post JSON round-trips; missing keys keep defaults.
    TestJsonRoundTrip.cpp
    # GUI shell state machine, and the app's ImGui panels laid out offscreen (no window).
    TestUiShell.cpp
    TestUiCommands.cpp
    TestVrGovernor.cpp
    # App/State/WindowPacing: window mode and size remembered, frame limit combo for any cap.
    TestWindowPacing.cpp
    TestVrEye.cpp
    TestLensKernel.cpp
    TestFoveation.cpp
    # Bounds of the preview's redshift cull and the automatic far-field radius (CPU; GPU twin).
    TestRedshiftCull.cpp
    TestGpuRedshiftCull.cpp
    # Far-field bending vs the integrator (CPU, float port of the shader) and the GPU kernel vs the port.
    TestWeakFieldKerr.cpp
    TestGpuWeakField.cpp
    # The shortcut's gate on rays heading away from the hole (CPU against the integrator; GPU kernel).
    TestWeakFieldGate.cpp
    TestGpuWeakFieldGate.cpp
    TestDesktopInput.cpp
    TestGuiLayout.cpp
    TestPlaybackStrip.cpp
    TestEnv.cpp
    # Output dither: the noise and the dithered PNG conversion (CPU twin of the display pass).
    TestOutputDither.cpp
    # Display encode for deep and HDR swapchains: PQ, scRGB, BT.2020, the headroom curve (CPU).
    TestDisplayEncode.cpp
    TestToneMapHeadroom.cpp
    TestCliDecimal.cpp
    # The desktop output's settings: dither auto, paper white and peak, env overrides, names.
    TestDisplaySettings.cpp
    TestThreadPool.cpp
    # SPIRV-Reflect over the compiled shaders (Renderer/SpirvReflect): CPU only, no device.
    TestShaderReflection.cpp
    # VkUnique (Renderer/VkUnique.h): move-only handle ownership, with a fake handle and deleter.
    TestVkUnique.cpp
    # VkCheck.h: acquire / present result handling (proceed, recreate, fatal), VK_CHECK text.
    TestVkCheck.cpp
    TestBootProgress.cpp
    TestBootScreen.cpp
    # GPU harness: dispatches Shaders/Tests/ShaderTests.hlsl (the shipped HLSL) on Vulkan.
    TestGpuShaders.cpp
    # IntegrateKS on the GPU: disk crossing convergence order, reject-exhaustion path.
    TestGpuIntegrator.cpp
    # The near-star buffer as the GPU reads it, by device address.
    TestGpuNearStars.cpp
    # StarfieldSky cost by part, BHR_SKY_COST=1 only
    TestGpuSkyCost.cpp
    # The preview's sparse fill (Reconstruct.hlsl) against its stated rule.
    TestGpuReconstruct.cpp
    # The pilot-sample Jacobian fit (PilotJacobian.hlsli) and the sample list's wave append (GenerateSamples.hlsl).
    TestGpuJacobian.cpp
    TestGpuSamples.cpp
    # GPU post chain vs the CPU post backend (drift), and its 720p cost.
    TestGpuPost.cpp
    # GPU swapchain encode pass vs the closed forms; the 8-bit display pass vs its old source.
    TestGpuDisplay.cpp
    # Golden-image compare: the library on synthetic images (CPU) and the full-render scenes (GPU).
    TestGolden.cpp
    # The EXR writer and reader: parts, names, types, values, attributes, atomic writes.
    TestExrWriter.cpp
    TestRenderExr.cpp
    # The EXR metadata blocks: observer, ship, forces, time.
    TestExportMetadata.cpp
    # Picture export: colour spaces and encoders, the PNG 16 / TIFF / JPEG XL / AVIF writers read back.
    TestColorSpace.cpp
    TestImageWrite.cpp
    TestGpuGolden.cpp
    # VHS record/playback chain (CPU reference).
    TestVhs.cpp
    # VR hidden-area mask rasteriser (header-only, CPU).
    TestHiddenAreaMask.cpp
    # VR panel ray math and the hand pointer state machine (CPU).
    TestVrPanel.cpp
    TestVrPointer.cpp
    # The command lines of the renderer and the PostProcessor (CLI11), parsed without running them.
    TestAppCommandLine.cpp
    TestPostCommandLine.cpp
    # Display detection's pure parts and the swapchain output mode choice (Platform, no OS calls).
    TestOutputMode.cpp
    # Files saved by the v1.0.0 release (Tests/Fixtures/v1.0.0) still load.
    TestLegacyFiles.cpp
    # The planet atmosphere: spectral CPU reference and the parameter model.
    TestAtmosphereReference.cpp
    TestAtmosphereDerive.cpp
)
# AppCore: Timeline and FlightModel (pure CPU). Vulkan for the GPU harness: the same
# loader the renderer links (BHR_VULKAN_LIB, cmake/BhrTargets.cmake).
target_link_libraries(BlackHoleTests PRIVATE GTest::gtest_main AppCore UI Utils Physics Universe View Sky Atmosphere PostProcessBackend PostProcessGpu PostProcessorCli Assets Platform VR
    nlohmann_json::nlohmann_json ${BHR_VULKAN_LIB} Vulkan::Headers unofficial::spirv-reflect)
target_compile_definitions(BlackHoleTests PRIVATE
    BHR_SHADER_TEST_SPV="${CMAKE_BINARY_DIR}/Shaders/Tests/ShaderTests.spv"
    BHR_SHADER_DIR="${CMAKE_BINARY_DIR}/Shaders"
    BHR_TEST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Fixtures"
    BHR_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Golden")
if(TARGET BlackHoleRenderer)
    add_dependencies(BlackHoleTests BlackHoleRenderer)
    target_compile_definitions(BlackHoleTests PRIVATE BHR_GOLDEN_RENDERER="$<TARGET_FILE:BlackHoleRenderer>")
endif()
if(TARGET Shaders)
    add_dependencies(BlackHoleTests Shaders)
endif()
if(BHR_SIMD OR BHR_TERRAIN_SIMD)
    target_link_libraries(BlackHoleTests PRIVATE hwy::hwy)
endif()
if(BHR_SIMD)
    set_source_files_properties(TestPixelConversion.cpp PROPERTIES COMPILE_DEFINITIONS BHR_SIMD=1)
endif()
if(BHR_TERRAIN_SIMD)
    set_source_files_properties(TestPlanetSystem.cpp PROPERTIES COMPILE_DEFINITIONS BHR_TERRAIN_SIMD=1)
endif()
gtest_discover_tests(BlackHoleTests)
