# Architecture

This page maps the code: the executables and libraries, the shaders, how a frame flows through the app, and how the full render, the preview, VR and post-processing are organised. The physics inside the shaders is on [Physics](Physics.md), the HLSL rules on [Shader conventions](Shader-Conventions.md), building on [Building](Building.md).

The renderer is C++20 on Vulkan 1.3. All GPU work is HLSL compute shaders compiled by DXC to SPIR-V. Nothing is rasterised except the ImGui overlay.

## Executables

| Target | Source | What it is |
|---|---|---|
| `BlackHoleRenderer` | `Source/App` | The app: interactive viewer, render mode, timeline, flight mode, VR, headless render jobs. |
| `BlackHoleTests` | `Tests/` | One GTest executable for every unit test and the GPU shader harness. See [Testing](Testing.md). |
| `PostProcessor` | `Source/PostProcessor` | Command-line grade of an EXR with the shared post-process code, on the CPU or (`--gpu`) the GPU chain. See [Post-processing](Post-Processing.md). |
| `FlareLab` | `Source/FlareLab` | Interactive lens-flare tuning on synthetic HDR scenes, with the CPU post-process backend. |
| `ParticleLab` | `Source/ParticleLab` | Interactive simulator of massive particles on Kerr geodesics, with a splat renderer and an SPH volume renderer. |
| `SkyPreview` | `Source/Tools` | Command-line look-dev tool for the procedural sky. See [Sky and starfield](Sky-and-Starfield.md). |

## Libraries (`Source/`)

Each folder is a static library unless noted. They are listed in the order the top-level `CMakeLists.txt` adds them.

| Library | Contents |
|---|---|
| `Utils` | `Math.h` (glm types, `BlackbodyToRGB`), `Env.h` (environment flags and numbers), `Log` (spdlog), `ThreadPool` (one persistent worker pool for CPU loops), `Half.h` (float to half), `FileIO`, `GpuQualifiers.h` (`BHR_HD` host/device qualifier). No Vulkan. |
| `Physics` | Header-heavy, templated on `float` / `double`: `KerrSchild.h` (metric, inverse, analytic derivatives, finite-difference oracle), `Geodesic.h/.cpp` (Hamiltonian state, RHS, RK4, step heuristic, CPU Dormand-Prince reference), `Tetrad.h` (observers, tetrads, camera rays), `Particle.h` (timelike geodesics), `Ship.h` (the flight-mode ship). The renderer does not run these: it runs the HLSL ports. They are the reference the CPU tests check, and they drive ParticleLab and the ship. |
| `Sky` | `SkyModel.h` (the host build of `Shaders/FlatSpace/SkyModel.hlsli`, compiled as C++) and `SkyGenCore` (the procedural star catalog). |
| `Platform` | `Window` (GLFW), `Timer`, `DisplayInfo` (each monitor's HDR state, luminance and SDR white level: DXGI and DisplayConfig on Windows, a stub elsewhere) and `OutputMode` (the pure swapchain output mode choice). See [HDR output](HDR-Output.md). |
| `Renderer` | Vulkan plumbing: `VulkanContext` and `Swapchain` (vk-bootstrap), `Device`, `FrameResources` (3 frames in flight), `Buffer`, `Image`, `DescriptorAllocator`, `PipelineCache` (persisted to `pipeline_cache.bin`), `GpuCtx` (the device, allocators and pipeline cache passes are created with, `Renderer::Gpu()`), `ShaderModule`, `SpirvReflect`, `ComputePass`, `GpuTimestamps`, `BloomPyramid`, `DisplayPass` (the last pass before the swapchain or a VR submit image: display transform and output dither, `DisplayParams.h`), `OutputEncodePass` (deeper and HDR swapchains: composes the UI layer over the picture in nits and encodes sRGB, scRGB or HDR10 into the swapchain's bit layout), `Present.cpp` (the blits to the swapchain or the compose image, the CPU boot frame), `RendererOutput.cpp` (the output mode: surface pairs, swapchain recreation, HDR10 metadata), `VkHelpers` (barriers, immediate submits), `VkCheck.h` (`VK_CHECK`), `VkUnique.h` (sole ownership of one handle: move-only, destroyed once by `reset()`, a move-assignment over it or its destructor; `UniquePipeline`, `UniqueDescriptorPool`, ... carry their `VkDevice`). Ownership rule: GPU resources are move-only, never copied. `Buffer`, `Image`, `ShaderModule` and `ComputePass` keep the device and allocator they were created with, so `Destroy` (= `reset()`) is idempotent; their owner still releases them explicitly before the device goes (`Renderer::Shutdown` and `Application::Shutdown` keep the order), and the destructors of `Buffer`, `Image` and `ComputePass` only log one that was never released ("leaked at destruction") instead of touching a device that may be gone. `DescriptorAllocator` and `GpuTimestamps` hold their pools in `VkUnique`s (rule of zero; `Shutdown` is a reset). `Renderer` owns the device, the swapchain, the shared HDR storage image (its `StorageImageGeneration()` tells the passes that write it when it was recreated), the preview display pass, blits to the swapchain, and readbacks (pixels to the host; writing them to EXR is the caller's, `App/Capture.cpp`). |
| `View` | `Camera` (pose, projection, `CameraData` UBO). `invViewProj` has no translation, so float32 keeps ray directions accurate far from the origin. |
| `Universe` | Pure CPU, unit-tested: `Coords.h` (tiered positions: universe, galaxy, system, body), `TierSwitch.h` (tier changes with hysteresis), `Generator` (the seeded galaxies and stars, generated per cell on demand), `NearStars` (the generated stars near the camera, binned for the GPU), `ObjectId.h` (a stable 64-bit id per generated object: a hash of tier, cell, index in the cell and the frame's scope, with the object's `Kind` in the top bits), `LevelSelect.h` (the one level-of-detail rule: culled, glow, point, disc or surface from size, distance, brightness and the pixel footprint, on the starfield's thresholds, with hysteresis), `ActiveSet` (the bounded set of objects held one by one around the camera: a fixed-capacity block per kind, handles of slot and generation, an open-addressing id table, eviction by rank, the parent hierarchy, top-k; no allocation after construction), `UniverseNav.h` (the camera's exact place in the tiers and the hole-relative position derived from it), `Units.h` (display units for distances and speeds). |
| `Assets` | `ExrWriter` (multi-layer EXR), `ImageLoader` (HDR / EXR / LDR to linear float), `ImageWriter` (8-bit PNG for the tools), `MeshBvh` (OBJ / glTF / GLB load, normalise, BVH build, CPU reference traversal). |
| `FlatSpace` | `SkyRenderer`: bakes the procedural sky into a cubemap on the GPU (background, star splat, finishing pass) or builds one from an equirectangular or six-face image. `SkyTracePass`: the flat sky pass (`SkyTrace.hlsl`) into the renderer's storage image, with the far tier's point lens and point of light; the app's `LiveView` holds it. |
| `PostProcessBackend` | `CpuPostProcessBackend`: runs the post-process grade on the thread pool, on plain RGBA16F buffers, without Vulkan. It also compiles the `PostProcessCore` sources. |
| `PostProcessCore` | Not a library of its own (compiled into `PostProcessBackend`). `PostSettings.h` (the settings), `PostFrameBuilders` (per-frame host builders: `MakePostParams`, the failure styles' frame blocks), `PostKernels.h` (the C++ entry to the per-pixel math, which it includes from `Shaders/Post/PostShared.hlsli`; only for code that runs pixels), `PostFramePlan` (`PlanFrame`: every per-frame decision both backends consume, and `kPostStages`, the stage order), `LensFlareModel` (diffraction PSF by FFT, `Fft.h`, and the ghost table), `LensBloom`, `LensCrack`, `PostEffects` (effects, drivers, events), `Vhs`, `PostSettingsJson`, `PostEffectTypes.h`. |
| `PostProcessGpu` | `GpuPostChain`: the same grade as compute passes (`Shaders/Post/`) over one RGBA16F image, for the live preview, the full render while it traces, and the VR eyes. `HeadlessGpuPost`: the chain on its own Vulkan device without a window, for `PostProcessor --gpu` and the GPU post tests. |
| `ParticleBackend` | Advances massive particles on Kerr geodesics: `CpuParticleBackend` always, plus `CudaParticleBackend` and Vulkan/CUDA interop when a CUDA compiler is found. Used only by ParticleLab. |
| `BlackHole` | Header-only (an interface library, pure CPU): `BlackHoleParams.h` (all scene parameters, ISCO, horizon, tidal radius, and `ToGpu` to the 304-byte `GpuBlackHole` UBO mirrored by `Shaders/BlackHole/BlackHoleCommon.hlsl`) and `UnitCosts.h` (the trace-unit cost model). |
| `Trace` | The full-render tracer and the traced body on the GPU, for any body kind: `TileRenderer` (the full render; it reads the traced body's parameters through the pointer it is given) and `TracedBodyGpu` (owns the `GpuBlackHole` UBO and the mesh BVH buffers that `TileRenderer`, `SparseRenderer` and the sky pass bind; it renders nothing, and the parameters it uploads belong to the app's `Scene`). |
| `Progressive` | `SparseRenderer`: the progressive preview, also used once per eye in VR and as the far-tier probe. |
| `UI` | `ImGuiBackend` (ImGui on GLFW + Vulkan, docking, FreeType), `UiKit` (fonts, style, colours, small widgets), `PauseMenu`, and the header-only `BloomControls.h` and `PostEffectControls.h`. |
| `VR` | `VRSystem`: OpenVR (SteamVR) backend and a simulated headset behind one interface (frames and eyes in `VRSystem.cpp`, controllers in `VRSystemInput.cpp`, the panel overlay in `VRSystemOverlay.cpp`, haptics, beam and dot in `VRSystemPointer.cpp`). The hand pointer is pure CPU code, tested without a runtime: `PanelMath.h` (ray against a flat or cylinder panel) and `PanelPointer` (per-hand state machine and the one-owner rule); `App/Ui/VrPointerFeed` turns the owning hand into ImGui input, queued after the window's own. |
| `App` | Two targets. `AppCore` (library, no Vulkan or ImGui, shared with the tests): `Timeline`, `FlightModel`, `UserSettings` (`user/settings.json`), `State/UiShell` (the GUI state machine), `Ui/PlaybackStrip`, and the free functions over the app state in `State/` (`ModeState`: which renderer draws the frame and at what quality; `CameraMotion` and `EditWatch`: what restarts the trace; `TimelinePlayer`: the timeline transport; `PostState`: the per-frame post resolve; `VrGovernor`: the VR frame-rate governor `StepGovernor`; `VrEye`: a headset eye's camera `BuildVrEyeCamera`; `DesktopInput`: the pointer step `StepMouse`; `Ship`: flight mode, the flight step that keeps the camera and the tiered nav together, the restart after a preset, the jump to a star; `FrameView`: `BuildView`), `CommandLine` (`ParseAppArgs`: the command line with CLI11, no side effects, tested). `BlackHoleRenderer` (executable): `Main.cpp` (runs `ParseAppArgs`, relaunch for entering or leaving VR), `Application.cpp` (init, input, render modes, jobs), `Frame.cpp` (the frame loop and its steps), `ApplicationUI.cpp` (switching the GUI states, `MakeUiView`), `ApplicationScene.cpp` (mesh import, sky reloads and `HandleResize`, which re-binds the tracers after either and after a new render size), `UiExec.cpp` (`ExecUiCommands`: the only place a GUI action takes effect), `Ui/` (one file per GUI part: `MainMenu`, `SidePanel`, `PauseScreens`, `RenderStudio`, `PostPanels`, `JobControls`, `Hud`, `CornerHud`, `Cockpit`, `TimelineUi`, `StatsOverlay`, `BodyPanel`, `Inspector`, `SkyPanel`, `VrPanel`, `VrPointerFeed`; shared helpers in `UiHelpers.h` and, window-free and tested, `UiFormat.h`; see GUI panels below), `SettingsIO.cpp` (`user/settings.json`: free functions over a `SettingsRefs` of the structs the settings live in and a `SettingsStore`), `Calibration.cpp` (`calibration.json`), `ScenarioIO.cpp` (scenario files, presets, recent list, last session), `Capture.cpp` (full screen, the display choice, screenshots, the EXR metadata), `Frame/` (the frame's steps as free functions over narrow contexts: `FramePrepare`, `FrameRecord`, `FramePresent` (the frame into the swapchain through the display pass, the dither setting, the CPU grade), `DisplayOutput` (polls the window's monitor and asks the renderer for the output mode; settings in `State/DisplaySettings.h`), `FramePacing`, `FarProbe`, `TracerDeps`), `ApplicationVR.cpp` (VR start-up, controllers, in-headset panel), `VrFrame.cpp` (the VR frame and its steps, the governor's cost measurement), `KeyBindings`. Headers: `FarTier.h`, `AppUtil.h`. `Application.h` includes no Vulkan, ImGui or GLFW header: the GPU parts (`Renderer`, `TileRenderer`, `LiveView`, `VrState`, `FarProbe`, `NearStarStream`) and the GUI's own state (`Ui/Gui.h`: menus, panels, HUD, key bindings, the command queue) are held by `unique_ptr`, and the application's own source files get their complete types from `AppParts.h`. The state `Application.h` holds, grouped by concern: `State/RenderJob.h` (render modes, quality, jobs, the headless request), `Ui/SkyUi.h`, `VrState.h` (eyes, in-headset panel, rig; its knobs are `State/VrSettings.h`), `Ui/UiState.h` (main menu, render mode, HUD, side panel, timeline and mesh fields), and the small structs in `State/`, one owner each: `Scene` (the camera, its tiered place `UniverseNav`, the `ActiveSet` of objects around it, the world seed, and the black holes' `BlackHoleParams` in an array parallel to the hole block, the home hole first; `Application::TracedBody()` is the hole being traced; `SelectHoleLevels` gives each hole its `LevelSelect` level on the far tier's thresholds, not yet used for drawing; no renderer), `ModeState`, `CameraMotion`, `EditWatch<Key>` (one per editable body; the black hole watches its `SceneChangeKey`), `TimelinePlayer`, `PostState`, `LiveView` (preview tracer, the far tier's sky pass and live post chains; its knobs are `PreviewSettings`), `JobRunner`, `DesktopInput`, `WindowPacing`. Functions that judge a body (far tier, timeline sample, post track) take its `BlackHoleParams` as a parameter. |
| `PostProcessor` (executable) | `main.cpp`; its command line is the `PostProcessorCli` library (`CommandLine.cpp`, `ParsePostArgs` with CLI11, shared with the tests). |
| `LabHost` | The window + Vulkan + ImGui harness shared by FlareLab and ParticleLab, built from the `Renderer` wrappers without the full `Renderer`. |
| `FlareLab`, `ParticleLab`, `Tools` (executables) | See [Executables](#executables). |

### Layers

Every library includes `Source/`, so the link graph does not stop an include; `tools/check-layers.sh` does (see [Building](Building.md#layer-rules)). Each folder sits on a layer and includes only headers from its own or a lower layer; folders marked CPU never include a GPU folder.

| Layer | Folders | Kind |
|---|---|---|
| 0 base | `Utils` | CPU |
| 1 platform | `Platform`, `VR` | |
| 2 GPU device | `Renderer` | GPU |
| 3 domain | `Physics`, `Sky`, `Universe`, `View`, `BlackHole`, `PostProcessCore` | CPU |
| 4 services | `Assets`, `PostProcessBackend`, `ParticleBackend` | CPU (`ParticleBackend`: either) |
| 5 passes | `FlatSpace`, `PostProcessGpu` | GPU |
| 6 full-render tracer | `Trace` | GPU |
| 7 preview tracer | `Progressive` | GPU |
| 8 UI | `UI`, `LabHost` | |
| 9 programs | `App`, `Tools`, `PostProcessor`, `FlareLab`, `ParticleLab` | |

The GPU device layer sits under the domain so that it knows neither cameras nor files. `tools/layer-allowlist.txt` lists no exception (it may only shrink; new code follows the table). `App` is one folder for both `AppCore` (no Vulkan) and the executable, so the check does not separate them.

## Shaders (`Shaders/`)

Every entry-point shader is listed in `BHR_SHADERS` in `cmake/CompileShaders.cmake`, has entry point `main`, and compiles to `build/Shaders/<folder>/<name>.spv`. The build copies these to `<bin dir>/Shaders/`, and the programs load them from `Shaders/...` relative to the working directory. Files not listed as entry points are includes.

| Folder | Entry points | Includes |
|---|---|---|
| `BlackHole/` | `TileTransport` (full render, fp64), `AnalyticShadow` (optional closed-form shadow pass, same layout as `TileTransport`) | `KerrSchildKS`, `GeodesicKS`, `TetradKS`, `CaptureKS`, `WeakField`, `Disk`, `DiskVolume`, `DiskPattern`, `SceneObject`, `SceneMesh`, `SkyLookup`, `SkyDoppler.hlsli`, `TransportCommon`, `BlackHoleCommon`, `Codes.hlsli` |
| `Progressive/` | `GenerateSamples`, `FixupIndirect`, `SparseTransport` (fp64), `SparseTransportF32` (fp32 build of the same source), `Reconstruct` | |
| `Composite/` | `Tonemap` (full-render composite and debug views), `BloomDownsample`, `BloomDown`, `BloomUpsample`, `PreviewDisplay` (the display pass: exposure and Reinhard for the preview and the VR eyes with post FX off, or a copy, plus the output dither), `OutputEncode`, `OutputEncode10` (the UI composed over the picture and the swapchain encode for deeper and HDR outputs) | |
| `Post/` | `PostOptics`, `PostSmear`, `PostHits`, `PostBloomBright`, `PostBloomDown`, `PostBloomUp`, `PostLensLoad`, `PostFft`, `PostFftMul`, `PostLensStore`, `PostFlare`, `PostComposite`, `PostLink`, `PostVhs` (the GPU post chain) | `PostShared.hlsli` (gathers the per-pixel effects, also compiled as C++: `PostConstants`, `PostCommon`, `PostFrameTypes`, `PostTonemap`, `PostBloom`, `PostFlare`, `PostStress`, `PostComposite`, `PostCamera`, `PostGrain`, `PostFftSources`, `PostVhs` with `PostVhsFrame`, `PostVhsRecord`, `PostVhsPlayback`), `PostCompat.hlsli` (the C++/HLSL common subset), `PostDither.hlsli` (the output dither, also compiled as C++), `PostDisplayEncode.hlsli` (PQ, scRGB, Rec.2020, the headroom curve, also compiled as C++: `PostProcessCore/DisplayEncode.h`), `PostGpu.hlsli` (per-frame block and binding table; entry shaders add the effect headers they run) |
| `FlatSpace/` | `SkyBackground`, `StarGen`, `SkyPostProcess` (cubemap bake), `EquirectToCube`, `SkyTrace` (flat sky pass with the far-tier point lens) | `SkyModel.hlsli` (also compiled as C++), `Starfield.hlsli`, `CubeFace.hlsli` |
| `ParticleLab/` | `ParticleClear`, `ParticleSplat`, `ParticleTonemap`, `VolumeClear`, `VolumeDeposit`, `VolumeResolve`, `VolumeTrace`, `VolumeComposite` | `ParticleCommon.hlsli`, `VolumeCommon.hlsli` |
| `Tests/` | `ShaderTests` (fp64), `ShaderTestsF32` | `TestCodes.hlsli` |
| `Common/` | | `Camera.hlsl` (ray reconstruction, sky LOD), `Random.hlsl` |

Where the tracers share code:

- `GeodesicKS.hlsl` (`IntegrateKS`) is the one integrator: the full render, the preview, VR and the GPU tests all call it.
- `TransportCommon.hlsl` holds what the full and the preview tracers must do identically: escape radius, scene struct, surface shading. `SkyLookup.hlsl` is the one sky lookup (with the Doppler shift) for every tracer.
- One source, two precisions: `SparseTransportF32.hlsl`, `ShaderTestsF32.hlsl` and `GenerateSamples.hlsl` define `KS_FP32` and `#define double float` before including the fp64 code (see [Shader conventions](Shader-Conventions.md#coordinates-and-precision)).

## Descriptor layouts by SPIR-V reflection

No descriptor layout is written by hand. `ComputePass::Create` (`Source/Renderer/ComputePass.*`) loads the `.spv`, reflects it with SPIRV-Reflect (`Source/Renderer/SpirvReflect.*`), and builds the set layouts, the push-constant range and the pipeline. `ComputePass::CreateSharingLayout` builds a second pipeline on another pass's layout; `AnalyticShadow` shares `TileTransport`'s this way.

Because DXC strips unused bindings, a declared but unused binding is missing from the reflected layout, and writing a descriptor for it crashes. The rules for shaders and host code are on [Shader conventions](Shader-Conventions.md#bindings). `ShaderReflection` tests pin the expected bindings of the sky-bake passes.

## Frame flow in the app

`Application::MainLoop` (`Source/App/Frame.cpp`) runs `Frame` once per frame, a fixed sequence of steps. `FrameClock` (`now`, `dt`, `frameNo`) drives it; `BuildView` makes one `FrameView` (`Source/App/FrameView.h`: camera data, render extent and aspect, field of view, the hole relative to the camera, camera moved, parameters changed, job, pause, headless, the effective mode and the far tier) that the later steps read. The steps after the start-up screen are free functions (`Source/App/Frame/`), each over a context struct of references to only what it uses (`ViewCtx`, `ModeChangeCtx`, `PrepareCtx`, `SkyLensCtx`, `RecordCtx`, `PresentCtx`, `CpuGradeCtx`, `TracerDeps`), built on the stack by `Frame` from the application's members: no allocation and no virtual call per frame; `BuildView` is pure CPU and tested (`Tests/TestFrameView.cpp`).

1. **Input and settings** (`BeginFrameStep`). Input (not for headless or capture runs), settings autosave, and the post-process drivers for this frame (`ResolvePost`).
2. **VR.** If VR is active, `RenderVRFrame` owns the whole frame (below) and the loop continues.
3. **Main menu.** If the GUI is on the start-up screen (`UiState::Startup`), nothing is traced: the GUI is drawn and presented. `--no-startup` / `BHR_NOSTARTUP=1` skips it.
4. **Timeline and job.** Timeline playback and the render job pose the camera and parameters for this frame (`UpdateTimelinePlayback`, `JobPreFrame`).
5. **Camera and far tier** (`BuildView`, `UpdateUniverseNav`, `ApplyModeChange`, `SetTracerUnloaded`). Camera data is built; the nav and the starfield's observer follow the camera. `UpdateFarTier` evaluates the distance tier (below), and `EffectiveMode()` resolves the render mode (below). A change of mode or, in `Full`, a camera move restarts the full render.
6. **Prepare.** `SyncCameraVelocity` drops a timeline 4-velocity the camera has left; `PrepareTrace` detects parameter changes (restarting the full render and invalidating the preview), sets draft quality, the per-submission GPU budget and composite suppression, and uploads the `GpuBlackHole` UBO.
7. **Render** (`RecordView`: `RecordSkyOnly`, `RecordPreview` or `RecordFull`), depending on the mode:
   - `SkyOnly`: `UpdateSkyLens` (`Frame/FarProbe.h`) sets the far-tier point lens and, in the progressive (auto) mode, the point of light; then `SkyTracePass::Dispatch` (`SkyTrace.hlsl`).
   - `Progressive`: `SparseRenderer::Render`. Once the preview has shown two full-density frames with nothing changed, tracing stops and the last picture is kept. With live post FX on, a `GpuPostChain` grades it, and only when its input or settings changed.
   - `Full`: `TileRenderer::Render` traces some units, then bloom and `Tonemap` into the shared storage image. With live post FX on (and no CPU grade owning the view), a second `GpuPostChain` grades the full render while it traces.
8. **Present.** `PresentView` (`Source/App/Frame/FramePresent.cpp`) sends every picture through a display pass (`DisplayPass`, `Composite/PreviewDisplay.hlsl`) into its own RGBA16F image and blits that into the swapchain: in `Progressive` and `SkyOnly` without post FX the linear storage image with the full render's exposure EV and Reinhard curve (no bloom); in `Full` the storage image as it is (already tone mapped by the composite or a CPU grade); with post FX the post chain's output as it is (`LiveView::postPresent`). The pass is out of place, so a held preview is never tone mapped twice, the post chains and the full render's seed still read linear HDR, and EXR captures and screenshots never see the dither. Then draw ImGui (or only the progress overlay when headless), submit.

   **Output format and dither.** The swapchain follows the window's monitor ([HDR output](HDR-Output.md)): HDR (scRGB fp16 or HDR10) when Windows HDR is on, else 10-bit or fp16 sRGB, else `B8G8R8A8_SRGB`; scripted runs and VR use the 8-bit one, and the VR submit images are `R8G8B8A8_SRGB`. In a deeper mode the picture is blitted into an RGBA16F compose image, ImGui draws into an 8-bit sRGB UI layer, and at `EndFrame` `OutputEncodePass` composes the two and encodes them for the swapchain. In the 8-bit mode every intermediate target is RGBA16F (B10G11R11 for the sky cubemap), so the only rounding to 8 bits is the blit into the sRGB target, which encodes and rounds in hardware without dither. The display pass therefore does that rounding itself (on 8-bit outputs only with "Dither mode" auto) (`Post/PostDither.hlsli`): sRGB encode, triangular noise of `ditherStrength` 8-bit steps from an integer hash of pixel, channel and seed, round to nearest, and decode to the linear value of exactly that code, which the blit then re-encodes to the same code. The seed (`LiveView::ditherFrame`) advances only on frames that changed the picture, so a held image does not crawl; the VR eyes use the frame counter (and differ per eye). Strength 0 writes the value untouched.
9. **After submit** (`EndFrameStep`). `JobPostFrame` writes the EXR when a job's frame is complete. `CpuGradeStep`: if the CPU grade is enabled and the full render has converged in the normal view, the HDR image is read back, graded once by `CpuPostProcessBackend`, and uploaded to the display image; `TileRenderer` then skips its own composite so the grade stays on screen.
10. **Throttle.** During a job, `ThrottleGpu` (`Frame/FramePacing.h`) sleeps to hold the GPU duty cycle (below; the sleep is the pure `JobThrottleSleepMs`).

When a job runs with the window minimised, `RenderJobFrameMinimized` does the same per-frame state handling without presenting.

### GUI panels

`DrawUI` builds a `UiView` once per frame (`Source/App/Ui/UiView.h`: a read-only snapshot of the trace, the flight, the camera and the window), draws the panels, then runs `ExecUiCommands` (`Source/App/UiExec.cpp`). The panels in `Source/App/Ui/` are free functions over the `UiView`, the state structs they edit (sliders write those directly) and a `UiCommands` queue (`Ui/UiCommands.h`): an action with side effects (start a job, load a scenario, change a preset, enter or leave render mode, quit) is pushed as a `UiCommand`, a `std::variant` of small structs, into a fixed array of 32. `Exec` hands each to a handler in order and clears the queue; a full queue drops the command and counts it (`Tests/TestUiCommands.cpp`). `DrawGui` (`Ui/Inspector.cpp`) picks the panels for the GUI state from a `GuiRefs` of the state structs; the inspector groups (`Ui/Inspector.cpp`, `Ui/SkyPanel.cpp`, `Ui/VrPanel.cpp`) take only the structs they edit, so no file under `Ui/` includes `Application.h`. A command runs later in the same frame, right after the GUI: a value a panel shows is the frame's snapshot, and the effect of a click shows from the next frame on.

### Render modes

`RenderMode` is `SkyOnly`, `Progressive` or `Full`, and the full render has two qualities, `Draft` (fp64, 1 ray per pixel) and `Final` (adaptive supersampling up to `ssaaSamples`, default 16).

- In the default `Progressive` mode, `EffectiveMode` returns `SkyOnly` when the far tier is above 0 (not in VR, not in render mode, not during a job, not with the physical starfield). It returns `Full` after a quick-render request, or when the opt-in idle refine has seen no change for its delay (default 2 s). Otherwise it stays `Progressive`. A quick render uses its own quality (`Draft` by default).
- Explicit `Full` (and every render job) uses the full-quality setting.
- The analytic shadow checkbox swaps the full render's transport for `AnalyticShadow.hlsl`.

### Distance tiers

`Source/App/FarTier.h` is pure maths with unit tests (`Tests/TestFarTier.cpp`). Tier 0 traces. Tier 1 switches to the flat sky pass: the hole becomes a weak-field point lens, and the unresolved disk, star and object become one point of light, whose flux is measured by tracing a 32x32 probe with a separate `SparseRenderer` and scaled by `1/d^2` between probes. Tier 2 also frees the preview's per-pixel targets (`SetTracerUnloaded`). The thresholds are on [Physics](Physics.md#distance-tiers). `BHR_FAR_LOG=1` logs the decisions.

## Full render: the unit scheduler

`TileRenderer` (`Source/Trace/TileRenderer.*`) traces into full-frame targets: `hdrColor` (RGBA16F), `hitMask`, `stepCount`, `ssaaCount` (R32_UINT), `closestR` (R32F) and `escapeDir` (RGBA16F). `Restart()` clears them, and the trace then advances over many frames until `IsComplete()`.

- **Units.** The frame is walked left to right in stripes of 8 rows. Each unit is `batchWidth x 8` pixels with `batchWidth = max(8, (256 / max(1, ssaa/4)) & ~7)`, a size known to be safe against the Windows GPU watchdog (TDR, about 2 s). Units write disjoint pixels and need no barrier between them, so the GPU overlaps them.
- **Cost classes.** Each unit is classified by the straight-line impact parameter of its corner rays (and of the hole's screen position if it falls inside the unit): `ring` if under 9 M, `near` if inside the influence radius, else `far`.
- **GPU-time budget.** Every frame records units in order until the predicted cost reaches the budget. The predicted cost is the per-class ms/unit, measured with GPU timestamps a few frames late. An unmeasured class is measured alone; until then the code assumes a pessimistic multiple of a cheaper class. If even the first unit of a frame would exceed the budget, it is narrowed (a multiple of 8 pixels) to fit. Budgets: 50 ms live, 150 ms for a job started from the GUI, 400 ms headless (`--budget`), clamped to 4..1000 ms. `BHR_TRACE_MAX_UNITS=N` caps the units per frame, and `BHR_TRACE_BATCH=1` logs every unit.
- **Calibration cache.** `calibration.json` in the working directory stores the learned ms/unit per class. The key combines the GPU name, resolution, SSAA, step budget and step size. Jobs seed from it, so their first frames are already full size, and save it when they finish. Delete the file to re-measure.
- **Composite suppression.** During a job nothing is composited while the trace is incomplete; the completing frame composites.
- **Duty cycle.** `ThrottleGpu` keeps a job's measured GPU busy time at or below `duty x wall time` by sleeping between frames. The default is 0.8 for a job started from the GUI; `--duty` sets it for a headless run, whose default is 1.0.
- The analytic shadow mode keeps a simpler schedule: full-width bands sized to about 80 ms each.

Inside `TileTransport.hlsl` each pixel traces 4 pilot samples (sample 0 at the centre, the rest an R2 sequence rotated per pixel). If they disagree (different outcome, a relative luma spread, or any sample with `sweep > 3 pi`), it escalates to the full sample count. The sky is prefiltered by the lensed footprint (see [Physics](Physics.md#sky)). With the physical starfield on, pixels whose pilots agree evaluate the stars once through a Jacobian fitted to the pilots instead of per sample, so the stars no longer feed the luma-spread test.

The composite (`RecordComposite`) runs the bloom pyramid and `Tonemap.hlsl`, which also renders the debug views: hit mask, step count, closest approach, SSAA count and escape direction. The CMake option `BHR_NO_DEBUG_LAYERS` compiles the auxiliary channels out on the host side.

## Progressive preview

`SparseRenderer` (`Source/Progressive/SparseRenderer.*`) runs four passes per frame:

1. `GenerateSamples`: one thread per pixel decides whether the pixel is traced this frame (interleaved gradient noise against the current density) and appends it to a compact list. At full density the list is written directly, with no atomic counter. With the weak-field split on (the desktop preview always, VR with a fixed threshold), this pass also shades far rays in closed form and appends only the rays that need the integrator, thinned by their own density. The split happens before compaction, so idle threads do not occupy thread groups.
2. `FixupIndirect`: writes the indirect dispatch arguments from the sample count.
3. `SparseTransport` / `SparseTransportF32`: traces each listed pixel with the same integrator and shading as the full render, one ray per pixel. The preview's step budget is 384 by default on the desktop, separate from the full render's `maxSteps`.
4. `Reconstruct`: pixels traced this frame keep their colour. Untraced pixels get a Gaussian gather (radius 3) over traced neighbours. There is no temporal history.

The density follows a quality preset: coarse while moving, refining when still. Callers that pace frames themselves pin it (`SetFixedDensity`). The desktop preview traces in fp32 by default (`BHR_PREVIEW_FP64=1` for fp64).

## VR path

`Application::RenderVRFrame` (`Source/App/VrFrame.cpp`): wait for the compositor's pose, trace each eye with its own `SparseRenderer` (fp32, fixed density, a fixed weak-field threshold, a step cap), optionally grade each eye with its own `GpuPostChain` (`BHR_VR_POST=1` starts with it on; with it off each eye's `DisplayPass` applies the desktop preview's exposure and Reinhard), run each eye's `DisplayPass` (exposure and Reinhard, or a copy of the post chain's output, and the output dither), blit into the per-eye submit images, draw the desktop mirror and GUI, and submit to SteamVR. The eyes' trace dispatches are recorded back to back with no barrier between them (`RenderBegin` / `RenderTrace` / `RenderEnd`), so the GPU runs them together.

`UpdateVRQuality` measures the last frame's cost and hands it to `StepGovernor` (`Source/App/State/VrGovernor.h`, unit-tested), a frame-rate governor: it picks the render scale and ray density for the next frame, with floors that are user settings. Each eye's camera comes from `BuildVrEyeCamera` (`State/VrEye.h`, unit-tested) over the rig camera and the headset pose. `VRSystem` (`Source/VR/VRSystem.*`) hides OpenVR behind one interface. The headset's hidden-area mesh is rasterised once per eye (`Source/VR/HiddenAreaMask.h`) into a bit mask that `GenerateSamples` reads: those pixels are written black and never traced. It must be initialised before the Vulkan instance, because the compositor dictates extensions. A simulated headset (`--vr-sim`) exists for development. Entering or leaving VR recreates the application. See [VR](VR.md).

## Headless jobs

`--render-still` and `--render-sequence` (`Source/App/CommandLine.cpp`, `Source/App/Main.cpp`) start a render job with the window showing only a progress overlay. Each frame is a full render traced to completion and written as a multi-layer EXR by `WriteCaptureExr`: the linear beauty, a `post` layer when a current CPU grade of the frame exists, and the auxiliary channels unless `BHR_NO_DEBUG_LAYERS` is set. The layer list and metadata are on [Headless rendering](Headless-Rendering.md).

## Post-processing

The per-pixel grade is written once, in `Shaders/Post/PostShared.hlsli` and the per-effect headers it includes, in a subset of HLSL that also compiles as C++ (`PostCompat.hlsli`). Two backends run it:

- **CPU** (`CpuPostProcessBackend`, `PostProcessBackend`): the reference. Used by the app's render-mode grade of a converged full render, by `PostProcessor`, by `FlareLab` and by the tests.
- **GPU** (`GpuPostChain`, `PostProcessGpu`): compute passes in `Shaders/Post/`, for the live desktop preview, the full render while it traces, the VR eyes, and `PostProcessor --gpu` (through `HeadlessGpuPost`). Host-side models (flare PSF, ghost table, lens kernel, crack field) are built on the CPU by the same code and uploaded. A few expensive features are approximated per frame; `GpuPostChain::LastApproximations` reports when.

Both backends take their per-frame decisions from one function, `PlanFrame` (`PostProcessCore/PostFramePlan.h`): which stages run (in the order of the `kPostStages` table), the bloom variant, the per-frame blocks, and, from the backend's `PostCaps`, which features it approximates and whether grain and the Classic failure run inside the composite (GPU) or as their own steps (CPU). The plan is pure and tested on the CPU (`Tests/TestPostPlan.cpp`); see [Post-processing](Post-Processing.md#how-the-chain-is-organised).

Settings, effects and the CLI are on [Post-processing](Post-Processing.md).

## ParticleLab and ParticleBackend

`ParticleLab` (`Source/ParticleLab`) integrates thousands of massive particles on exact Kerr geodesics, using `Physics/Particle.h` and the null-agnostic RK4 plus step heuristic. It spawns particles as a disk, ring, infall, shell or jet, and draws them with a GPU splat (`ParticleClear` / `ParticleSplat` / `ParticleTonemap`) or a volume renderer (SPH deposit on a voxel grid, then a traced composite). `ParticleBackend` steps the particles on a CPU thread pool, or on CUDA when the build found a CUDA compiler. CUDA is used nowhere else: the renderer and the post-processing never need it.
