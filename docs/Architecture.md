# Architecture

This page maps the code of the standalone renderer in `<repo>/custom_renderer/`: its modules and executables, its shaders, how a frame flows through the app, and how the full render, the preview, VR and the post-processing are organised. The physics inside the shaders is on [Physics](Physics.md). Building is on [Building](Building.md).

The renderer is C++20 on Vulkan 1.3. All GPU work is HLSL compute shaders compiled by DXC to SPIR-V (`cs_6_6`, `-fspv-target-env=vulkan1.3`). Nothing is rasterised except the ImGui overlay.

## Executables

| Target | Source | What it is |
|---|---|---|
| `BlackHoleRenderer` | `Source/App` | The app: interactive viewer, render studio, timeline, flight mode, VR, headless render jobs. |
| `BlackHoleTests` | `Tests/` | One GTest executable for every unit test and the GPU shader harness. See [Testing](Testing.md). |
| `PostProcessor` | `Source/PostProcessor` | Command-line grade of an EXR with the shared post-process core. See [Post-Processing](Post-Processing.md). |
| `FlareLab` | `Source/FlareLab` | Interactive lens-flare tuning on synthetic HDR scenes, with the same post-process core. |
| `ParticleLab` | `Source/ParticleLab` | Interactive simulator of massive particles on Kerr geodesics, with a splat renderer and an SPH volume renderer. |
| `SkyPreview` | `Source/Tools` | Command-line look-dev tool for the procedural sky. See [Sky-and-Starfield](Sky-and-Starfield.md). |

## Modules (`Source/`)

Each folder is a static library unless noted. They are listed in the order the top-level `CMakeLists.txt` adds them, which is also their dependency order.

| Module | Contents |
|---|---|
| `Utils` | `Math.h` (glm types, `BlackbodyToRGB`), `Env.h` (environment flags and numbers), `Log` (spdlog), `ThreadPool` (one persistent worker pool for CPU loops), `Half.h` (portable float to half), `FileIO`, `GpuQualifiers.h` (`BHR_HD` host/device qualifier), `VkCheck.h`. |
| `Physics` | Header-heavy, templated on `float` / `double`: `KerrSchild.h` (metric, inverse, analytic derivatives, finite-difference oracle), `Geodesic.h/.cpp` (Hamiltonian state, RHS, RK4, step heuristic, CPU Dormand-Prince reference), `Tetrad.h` (observers, tetrads, camera rays), `Particle.h` (timelike geodesics), `Ship.h` (the flight-mode ship). The renderer does not run these: it runs the HLSL ports. They serve as references, power ParticleLab and the ship, and are what the CPU tests check. |
| `Sky` | `SkyModel.h` (host view of `Shaders/FlatSpace/SkyModel.hlsli`, compiled as C++) and `SkyGenCore` (the procedural star catalog). |
| `Platform` | `Window` (GLFW) and `Timer`. |
| `Renderer` | Vulkan plumbing: `VulkanContext` and `Swapchain` (vk-bootstrap), `Device`, `FrameResources` (3 frames in flight), `Buffer`, `Image`, `DescriptorAllocator`, `PipelineCache` (persisted to `pipeline_cache.bin`), `ShaderModule`, `SpirvReflect`, `ComputePass`, `GpuTimestamps`, `BloomPyramid`, `VkHelpers` (barriers, immediate submits). `Renderer` owns the device, the swapchain, the shared HDR storage image, the flat-sky pass (`SkyTrace`), blits to the swapchain, and readbacks. |
| `Scene` | `Camera` (pose, projection, `CameraData` UBO). `invViewProj` has no translation, so float32 keeps ray directions accurate far from the origin. |
| `Assets` | `ExrWriter` (multi-layer EXR), `ImageLoader` (HDR / EXR / LDR to linear float), `MeshBvh` (OBJ / glTF / GLB load, normalise, BVH build, CPU reference traversal). |
| `FlatSpace` | `SkyRenderer`: bakes the procedural sky into a cubemap on the GPU (background, star splat, finishing pass) or builds one from an equirectangular or six-face image. |
| `PostProcessBackend` | `CpuPostProcessBackend`: runs `PostProcessCore` on the thread pool. It is Vulkan-free and works on plain RGBA16F buffers. |
| `PostProcessCore` | Not a library of its own (compiled into `PostProcessBackend`). `PostProcessCore.h` holds the per-pixel grade (tone map, bloom, grain, flare, camera effects). `IPostProcessBackend.h` is the backend interface. `LensFlareModel` precomputes the diffraction PSF (FFT, `Fft.h`) and the ghost table. |
| `ParticleBackend` | Advances massive particles on Kerr geodesics: `CpuParticleBackend` always, plus `CudaParticleBackend` and Vulkan/CUDA interop when a CUDA compiler is found. Used only by ParticleLab. |
| `BlackHole` | `BlackHoleParams.h` (all scene parameters, ISCO, horizon, tidal radius, `ToGpu` to the 304-byte `GpuBlackHole` UBO mirrored by `Shaders/BlackHole/BlackHoleCommon.hlsl`), `BlackHoleRenderer` (owns that UBO), `TileRenderer` (the full render). |
| `Progressive` | `SparseRenderer`: the progressive preview, also used once per eye in VR and as the far-tier probe. |
| `UI` | `ImGuiBackend` (ImGui on GLFW + Vulkan, docking, FreeType), `UiKit` (fonts, style, colours, small widgets), `BloomControls.h`. |
| `VR` | `VRSystem`: OpenVR (SteamVR) backend and a simulated headset behind one interface. |
| `App` (executable) | `Main.cpp` (command line, relaunch for entering or leaving VR), `Application.cpp` (init, main loop, render modes, jobs, calibration, far tiers), `ApplicationUI.cpp` (main menu, side panel, HUD, settings), `ApplicationVR.cpp` (VR frame, frame-rate governor, controllers, in-headset panel), `VRPostFX` (GPU per-frame post for VR and the live preview), `Timeline` (keys, interpolation, JSON), `FlightModel`, `KeyBindings`, `FarTier.h`, `Units.h`, `AppUtil.h`. |

## Shaders (`Shaders/`)

Every entry-point shader is listed in `cmake/CompileShaders.cmake` (`BHR_SHADERS`), has entry point `main`, and compiles to `build/Shaders/<folder>/<name>.spv`. The build copies these to `<bin dir>/Shaders/`, and the app loads them from `Shaders/...` relative to the working directory. Every shader depends on every `.hlsl`/`.hlsli`, so an include edit rebuilds them all. Files not listed below are includes.

| Folder | Entry points | Includes |
|---|---|---|
| `BlackHole/` | `TileTransport` (full render, fp64), `AnalyticShadow` (optional closed-form shadow pass, same layout as `TileTransport`) | `KerrSchildKS`, `GeodesicKS`, `TetradKS`, `CaptureKS`, `WeakField`, `Disk`, `DiskVolume`, `DiskPattern`, `SceneObject`, `SceneMesh`, `TransportCommon`, `BlackHoleCommon`, `Codes.hlsli` |
| `Progressive/` | `GenerateSamples`, `FixupIndirect`, `SparseTransport` (fp64), `SparseTransportF32` (fp32 build of the same source), `Reconstruct` | |
| `Composite/` | `Tonemap` (full-render composite and debug views), `BloomDownsample`, `BloomDown`, `BloomUpsample`, `VRComposite` (per-eye and live-preview post) | |
| `FlatSpace/` | `SkyBackground`, `StarGen`, `SkyPostProcess` (cubemap bake), `EquirectToCube`, `SkyTrace` (flat sky pass with the far-tier point lens) | `SkyModel.hlsli`, `Starfield.hlsli` |
| `ParticleLab/` | `ParticleClear`, `ParticleSplat`, `ParticleTonemap`, `VolumeClear`, `VolumeDeposit`, `VolumeResolve`, `VolumeTrace`, `VolumeComposite` | `ParticleCommon.hlsli`, `VolumeCommon.hlsli` |
| `Tests/` | `ShaderTests` (fp64), `ShaderTestsF32` | `TestCodes.hlsli` |
| `Common/` | | `Camera.hlsl` (ray reconstruction, sky LOD), `Random.hlsl` |

One source, two precisions: `SparseTransportF32.hlsl`, `ShaderTestsF32.hlsl` and `GenerateSamples.hlsl` define `KS_FP32` and `#define double float` before including the fp64 code. `TransportCommon.hlsl` holds what the full and the preview tracers must do identically: escape radius, scene struct, surface shading and sky lookup.

## Descriptor layouts by SPIR-V reflection

No descriptor layout is written by hand. `ComputePass::Create` (`Source/Renderer/ComputePass.*`) loads the `.spv`, reflects it with SPIRV-Reflect (`Source/Renderer/SpirvReflect.*`, included as `<spirv-reflect/spirv_reflect.h>`), and builds the set layouts, the push-constant range and the pipeline. `CreateSharingLayout` builds a second pipeline on another pass's layout; `AnalyticShadow` shares `TileTransport`'s this way.

The trap: DXC strips bindings the shader never uses, so a declared but unused HLSL binding is missing from the reflected layout. Writing a descriptor for it crashes inside `vkUpdateDescriptorSets` (a segfault, not a validation error). Rules: never leave an unused binding in a shader, and never write a descriptor for one. A shader that must keep a binding live writes something to it (`AnalyticShadow` writes the straight ray direction to `g_EscapeDir` for this reason). `ShaderReflection` tests pin the expected bindings of the sky-bake passes (see [Testing](Testing.md)).

## Frame flow in the app

`Application::MainLoop` (`Source/App/Application.cpp`), once per frame:

1. **Main menu.** If the GUI is on the start-up screen (`UiState::Startup`), nothing is traced: the GUI is drawn and presented. `--no-startup` / `BHR_NOSTARTUP=1` skips it.
2. **Timeline and job.** Timeline playback and the render job pose the camera and parameters for this frame (`UpdateTimelinePlayback`, `JobPreFrame`).
3. **Camera and far tier.** Camera data is built. A camera move restarts the full render. `UpdateFarTier` evaluates the distance tier (below).
4. **Effective mode.** `EffectiveMode()` resolves the render mode (below).
5. **Prepare.** `PrepareTrace` detects parameter changes (restarting the full render and invalidating the preview), sets draft quality, the per-submission GPU budget and composite suppression, and uploads the `GpuBlackHole` UBO.
6. **Render**, depending on the mode:
   - `SkyOnly`: `Renderer::DispatchSky` (`SkyTrace.hlsl`), with the far-tier point lens and the point of light in the progressive (auto) mode.
   - `Progressive`: `SparseRenderer::Render`. Once the preview has shown two full-density frames with nothing changed, tracing stops and the last picture is kept. With live post FX on, `VRPostFX` grades it on the GPU.
   - `Full`: `TileRenderer::Render`: traces some units, then bloom and `Tonemap` into the shared storage image.
7. **Present.** Blit to the swapchain, draw ImGui (or only the progress overlay when headless), submit.
8. **After submit.** `JobPostFrame` writes the EXR when a job's frame is complete. If CPU post-processing is enabled and the full render has converged in the normal view, the HDR image is read back, graded once by `CpuPostProcessBackend`, and uploaded to the display image. `TileRenderer` then skips its own composite so the grade stays on screen.
9. **Throttle.** During a job, `ThrottleGpu` sleeps to hold the GPU duty cycle (below).

When a job runs with the window minimised, `RenderJobFrameMinimized` does the same per-frame state handling without presenting.

### Render modes ladder

`RenderMode` is `SkyOnly`, `Progressive` or `Full`, and the full render has two qualities, `Draft` (fp64, 1 ray per pixel) and `Final` (adaptive supersampling up to `ssaaSamples`, default 16).

- In the default `Progressive` mode, `EffectiveMode` returns `SkyOnly` when the far tier is above 0 (not in VR, not in the render studio, not during a job, not with the physical starfield). It returns `Full` after a quick-render request, or when the opt-in idle refine has seen no change for its delay (default 2 s). Otherwise it stays `Progressive`. A quick render uses its own quality (`Draft` by default).
- Explicit `Full` (and every render job) uses the full-quality setting.
- The analytic shadow checkbox swaps the full render's transport for `AnalyticShadow.hlsl`.

### Distance tiers

`Source/App/FarTier.h` is pure maths with unit tests (`Tests/TestFarTier.cpp`). Tier 0 traces. Tier 1 switches to the flat sky pass: the hole becomes a weak-field point lens, and the unresolved disk, star and object become one point of light, whose flux is measured by tracing a 32x32 probe with a separate `SparseRenderer` and scaled by `1/d^2` between probes. Tier 2 also frees the preview's per-pixel targets (`SetTracerUnloaded`). Thresholds and the formula are on [Physics](Physics.md). `BHR_FAR_LOG=1` logs the decisions.

## Full render: the unit scheduler

`TileRenderer` (`Source/BlackHole/TileRenderer.*`) traces into full-frame targets: `hdrColor` (RGBA16F), `hitMask`, `stepCount`, `ssaaCount` (R32_UINT), `closestR` (R32F) and `escapeDir` (RGBA16F). `Restart()` clears them, and the trace then advances over many frames until `IsComplete()`.

- **Units.** The frame is walked left to right in stripes of 8 rows. Each unit is `batchWidth x 8` pixels with `batchWidth = max(8, (256 / max(1, ssaa/4)) & ~7)`. This size is known to be safe against the Windows GPU watchdog (TDR, about 2 s). Units write disjoint pixels and need no barrier between them, so the GPU overlaps them.
- **Cost classes.** Each unit is classified by the straight-line impact parameter of its corner rays (and of the hole's screen position if it falls inside the unit): `ring` if under 9 M, `near` if inside the influence radius, else `far`.
- **GPU-time budget.** Every frame records units in order until the predicted cost reaches the budget. The predicted cost is the per-class ms/unit, measured with GPU timestamps a few frames late. An unmeasured class is measured alone; until then the code assumes a pessimistic multiple of a cheaper class. Budgets: 50 ms live, 150 ms for a background job, 400 ms headless (`--budget`), clamped to 4..1000 ms. `BHR_TRACE_MAX_UNITS=N` caps the units per frame, and `BHR_TRACE_BATCH=1` logs every unit.
- **Calibration cache.** `calibration.json` beside the executable stores the learned ms/unit per class. The key combines the GPU name, resolution, SSAA, step budget and step size. Jobs seed from it, so their first frames are already full size, and save it when they finish. Delete the file to re-measure.
- **Composite suppression.** During a job nothing is composited while the trace is incomplete; the completing frame composites.
- **Duty cycle.** `ThrottleGpu` keeps a job's measured GPU busy time at or below `duty x wall time` by sleeping between frames. The default is 0.8 (80 %) for a job started from the GUI. `--duty` sets it for a headless run, whose default is 1.0.
- The analytic shadow mode keeps an older schedule: full-width bands sized to about 80 ms each.

Inside `TileTransport.hlsl` each pixel traces 4 pilot samples (R2 sequence, rotated per pixel). If they disagree (different outcome, luma spread, or any sample with `sweep > 3 pi`), it escalates to the full sample count. The sky is prefiltered by the lensed footprint. See [Physics](Physics.md).

The composite (`RecordComposite`) runs the bloom pyramid and `Tonemap.hlsl`, which also renders the debug views: hit mask, step count, closest approach, SSAA count and escape direction. The CMake option `BHR_NO_DEBUG_LAYERS` compiles the auxiliary channels out on the host side.

## Progressive preview

`SparseRenderer` (`Source/Progressive/SparseRenderer.*`) runs four passes per frame:

1. `GenerateSamples`: one thread per pixel decides whether the pixel is traced this frame (interleaved gradient noise against the current density) and appends it to a compact list. At full density the list is written directly, with no atomic counter. With the weak-field split on, this pass also shades far rays in closed form and appends only the rays that need the integrator. The split happens before compaction, so idle threads do not occupy thread groups.
2. `FixupIndirect`: writes the indirect dispatch arguments from the sample count.
3. `SparseTransport` / `SparseTransportF32`: traces each listed pixel with the same integrator and shading as the full render. The preview's step budget is 384 by default on the desktop. It is separate from the full render's `maxSteps` (default 1024, `BHR_MAXSTEPS`).
4. `Reconstruct`: pixels traced this frame keep their colour. Untraced pixels get a Gaussian gather (radius 3) over traced neighbours. There is no temporal history.

The density follows a quality preset: coarse while moving, refining when still. Callers that pace frames themselves pin it (`SetFixedDensity`). The desktop preview traces in fp32 by default (`BHR_PREVIEW_FP64=1` for fp64).

## VR path

`Application::RenderVRFrame` (`Source/App/ApplicationVR.cpp`): wait for the compositor's pose, trace each eye with its own `SparseRenderer` (fp32, fixed density, a fixed weak-field threshold, a step cap), optionally grade each eye with `VRPostFX` / `VRComposite.hlsl` (exposure, bloom, tone map, film grain), blit into the per-eye submit images, draw the desktop mirror and GUI, and submit to SteamVR. The eyes' trace dispatches are recorded back to back with no barrier between them (`RenderBegin` / `RenderTrace` / `RenderEnd`), so the GPU runs them together.

`UpdateVRQuality` is a frame-rate governor. It picks the render scale and ray density for the next frame from the last frame's time, with floors that are user settings. `VRSystem` (`Source/VR/VRSystem.*`) hides OpenVR behind one interface. It must be initialised before the Vulkan instance, because the compositor dictates extensions. A simulated headset (`--vr-sim`) exists for development. Entering or leaving VR recreates the application. See [VR](VR.md).

## Headless jobs

`--render-still` and `--render-sequence` (`Source/App/Main.cpp`) start a render job with the window showing only a progress overlay. Each frame is a full render traced to completion and written as a multi-layer EXR. The layers are `raw` (linear), plus `post` when post-processing was applied, plus the auxiliary channels (`hitMask`, `stepCount`, `closestR`, `ssaaCount`, `escapeDir`) unless `BHR_NO_DEBUG_LAYERS` is set. The metadata block holds the parameters, camera pose and job details. See [Headless-Rendering](Headless-Rendering.md).

## Post-processing front-ends

The grade is written once, in `PostProcessCore.h`, as plain float C++ (marked `BHR_HD`). The only backend is `CpuPostProcessBackend`. It has three front-ends:

- **the app**: grades the converged full render on the CPU once per convergence (desktop "Post FX");
- **`PostProcessor`**: command-line grade of an EXR, writing a new EXR (and optionally a PNG);
- **`FlareLab`**: interactive flare tuning on synthetic scenes, built on the Renderer's low-level Vulkan wrappers without the full `Renderer`.

`VRPostFX` is a separate, simpler GPU path (exposure, bloom, tone map, grain) for the headset and the live preview, where a CPU round trip per frame is too slow. The lens flare stays CPU-only. See [Post-Processing](Post-Processing.md).

## ParticleLab and ParticleBackend

`ParticleLab` (`Source/ParticleLab`) integrates thousands of massive particles on exact Kerr geodesics, using `Physics/Particle.h` and the null-agnostic RK4 plus step heuristic. It spawns particles as a disk, ring, infall, shell or jet, and draws them with a GPU splat (`ParticleClear` / `ParticleSplat` / `ParticleTonemap`) or a volume renderer (SPH deposit on a voxel grid, then a traced composite). `ParticleBackend` steps the particles on a CPU thread pool, or on CUDA when the build found a CUDA compiler. CUDA is optional and used nowhere else. The renderer and the post-processing never use it.

## Source comments that no longer match the code

- The top-level `CMakeLists.txt` comment describes `PostProcessBackend` as "on CUDA GPU + CPU fallback". The CUDA post backend has been removed and only the CPU backend exists (as `PostProcessCore.h` and `Source/PostProcessBackend/CMakeLists.txt` say).
- `IPostProcessBackend.h` says "Two implementations" but lists only the CPU one.
- `SparseRenderer.h` describes `Reconstruct` as a "spatiotemporal fill-in"; it is spatial only (the temporal history was removed, see the header of `Reconstruct.hlsl`).
- `TileRenderer.h` calls itself "Milestone 4" with "two-phase tile-chunked" tracing. The trace is now the unit scheduler described above. (The `Tonemap.hlsl` composite is indeed still a plain Reinhard; the selectable operators, ACES and AgX, live in the CPU post-processing and in `VRComposite.hlsl`.)
