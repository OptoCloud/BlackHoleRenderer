# Testing

The renderer in `<repo>/custom_renderer/` has one test executable, `BlackHoleTests` (GoogleTest), plus a script that checks rendered images against closed-form results. This page covers what is tested, how to run it, how the GPU shader harness works, and how to add tests. For building, see [Building](Building.md). For the physics being tested, see [Physics](Physics.md).

## BlackHoleTests

`Tests/CMakeLists.txt` builds every `Tests/Test*.cpp` into one executable linked with `GTest::gtest_main`, and registers each test with ctest through `gtest_discover_tests`. Some app sources that are pure CPU code (`Source/App/Timeline.cpp`, `Source/App/FlightModel.cpp`, `Source/Renderer/SpirvReflect.cpp`) are compiled straight into the test binary. The binary depends on the `Shaders` target, and the GPU tests read the compiled `.spv` from the build tree (`build/Shaders/`), so it can run from its bin directory.

### Suites

| Suite | File | What it checks |
|---|---|---|
| `KerrSchild`, `OuterHorizon`, `IscoRadius`, `InfluenceRadius` | TestKerrSchild.cpp, TestBlackHoleParams.cpp | CPU metric, inverse, analytic derivatives against finite differences; horizon, ISCO and influence radius |
| `GeodesicKS`, `AdaptiveStep` | TestGeodesicKS.cpp, TestAdaptiveStep.cpp | CPU Hamiltonian integration and the step heuristic |
| `Tetrad`, `Camera` | TestTetrad.cpp, TestCamera.cpp | Observers, tetrads, camera rays, camera pose |
| `Particle`, `Ship`, `FlightModel` | TestParticle.cpp, TestShip.cpp, TestFlightModel.cpp | Timelike geodesics, the flight-mode ship and its controller |
| `ToGpu`, `CompanionStar`, `SceneObject` | TestBlackHoleParams.cpp | Parameter packing into the GPU UBO, star and object placement limits |
| `BlackbodyToRGB`, `Half` | TestMath.cpp | Colour and half-float helpers |
| `PostProcessCore`, `CpuPostProcessTest`, `LensBloom`, `LensDirt`, `LensFlareModel`, `LensFlareEmitters`, `ImageGhosts`, `CameraRealism`, `CameraStressTest`, `PhysicalGlitch` | TestPostProcess.cpp | The CPU post-processing |
| `SkyGen` | TestSkyGen.cpp | The procedural star catalog |
| `MeshBvh` | TestMeshBvh.cpp | Mesh BVH segment queries against brute force |
| `Timeline` | TestTimeline.cpp | Keys, interpolation, JSON round trip, telemetry |
| `FarTier` | TestFarTier.cpp | Distance-tier thresholds, mass scaling, hysteresis, culling |
| `Units`, `Env`, `ThreadPool` | TestUnits.cpp, TestEnv.cpp, TestThreadPool.cpp | Display units, environment parsing, the worker pool |
| `ShaderReflection` | TestShaderReflection.cpp | Reflected bindings and push-constant sizes of the sky-bake shaders (CPU only) |
| `GpuShaders`, `GpuShadersF32` | TestGpuShaders.cpp | The shipped HLSL on the GPU, fp64 and fp32 (below) |

## Running

From the bin directory (`<repo>/custom_renderer/build/bin/<Config>/` on Windows multi-config builds, `build/bin/` on single-config):

```
BlackHoleTests                                  # everything
BlackHoleTests --gtest_filter=-GpuShaders*      # CPU only (excludes GpuShaders and GpuShadersF32)
BlackHoleTests --gtest_filter=GpuShaders*       # GPU harness only
BlackHoleTests --gtest_filter=Timeline.*        # one suite
```

Through ctest, from `<repo>/custom_renderer`:

```
ctest --test-dir build -C Release --output-on-failure
ctest --test-dir build -C Release -E GpuShaders      # CPU only
ctest --test-dir build -C Release -R FarTier         # select by regex
```

`ShaderReflection` needs the compiled shaders but no GPU. It skips a shader that was not built.

Do not run GPU tests while a long render is running on the same GPU. They compete for the device, and a watchdog reset takes the render down too. During a Release render, a `RelWithDebInfo` build can run the CPU-only tests from `build/bin/RelWithDebInfo/` without touching the running executable.

## CI

`.github/workflows/build.yml` ("Build (custom_renderer)") runs on pushes to `master` and pull requests that touch `custom_renderer/`, and on manual dispatch. Matrix: `ubuntu-24.04` and `windows-latest`. Each job installs the Vulkan SDK (1.3.296.0), configures Release through vcpkg with `-DCMAKE_GTEST_DISCOVER_TESTS_DISCOVERY_MODE=PRE_TEST`, builds, and runs `ctest -C Release --output-on-failure`. CUDA is not installed, so the optional CUDA particle backend is not built. Runners have no GPU with fp64, so the `GpuShaders*` tests skip there.

## The GPU shader harness

The renderer's physics runs as HLSL, so the tests run the shipped HLSL itself on a GPU rather than a C++ copy of it.

- **Kernels.** `Shaders/Tests/ShaderTests.hlsl` includes the production headers (`GeodesicKS.hlsl`, which pulls in `KerrSchildKS`, `CaptureKS`, `Disk`, `DiskVolume`, `DiskPattern`, `SceneObject`; plus `TetradKS.hlsl` and `WeakField.hlsl`). It exposes one kernel per test case type, selected by a push constant (`TEST_*` in `Shaders/Tests/TestCodes.hlsli`, shared with the C++):

  | Code | Kernel |
  |---|---|
  | `TEST_EVAL` | `EvalKS`, `HamiltonianKS`, `RhsKS` at a point |
  | `TEST_RK4` | `n` fixed RK4 steps, max `|H|` along the way |
  | `TEST_CAMRAY` | `GenerateCameraRayObsKS` and its observer |
  | `TEST_TETRAD` | `BuildTetradKS` |
  | `TEST_INTEGRATE` | `IntegrateKS` with no disk, star or object |
  | `TEST_REDSHIFT` | `DiskRedshift` and `VolumeRedshift` in the plane |
  | `TEST_SCALAR` | `SqrtKS`, `KerrRadiusKS` |
  | `TEST_CAPTURE` | `GuaranteedCaptureKS` |
  | `TEST_WEAKFIELD` | `WeakFieldDeflectionCore` |

  Each thread reads 4 `double4` inputs and writes up to 8 `double4` outputs. The buffers are always float64.
- **fp32.** `Shaders/Tests/ShaderTestsF32.hlsl` compiles the same kernels with `KS_FP32` and `double` redefined to `float`, exactly as the preview and VR tracer (`SparseTransportF32.hlsl`) is built. The `GpuShadersF32` tests use it.
- **Host.** `Tests/TestGpuShaders.cpp` creates a minimal headless Vulkan 1.3 compute context, dispatches a kernel over a batch of cases (`GpuContext::Get().Run(TEST_X, inputs, f32)`), and checks the outputs.
- **Independent references.** The expected values are written out in the test file from scratch (a separate Kerr-Schild metric, the radial potential, the Bardeen circular-orbit redshift, the weak-field series). They do not reuse `Source/Physics`, so a bug shared by the CPU and GPU ports cannot hide.

What it covers (one test each unless noted):

- metric, Hamiltonian and force against the reference, the force against a finite-difference gradient of `H`;
- camera rays: null, unit frequency for the local observer, past-directed and aimed; the hovering observer hovers with zero angular momentum; the camera follows a supplied 4-velocity;
- the tetrad is orthonormal;
- RK4 conserves `H = 0`, `E`, `L_z` and the Carter constant, and is fourth order (error ratios of about 16 per step halving);
- integrator capture versus escape against the radial potential; the capture shortcut has no false positives;
- weak-field deflection to second order and the frame-dragging asymmetry; the weak-field shortcut against the integrator; the escape direction independent of the escape radius;
- disk redshift against the closed form;
- `SqrtKS` and `KerrRadiusKS` accuracy;
- fp32: camera rays null and unit frequency; the fp32 integrator agrees with fp64 (same outcome, and the same sky direction to a fraction of a pixel for escaped rays, away from the critical impact parameter).

### Device selection and skips

The harness takes the first device with Vulkan 1.3 and `shaderFloat64`, discrete GPUs first. `BHR_TEST_GPU=<substring>` picks a device by name (for example `llvmpipe` for Mesa's CPU Vulkan driver). Without a usable device every GPU test is **skipped**, not failed. `GpuShaders.DeviceReport` prints the device used.

### Tolerances

Tolerances must follow from physics or convergence order, never be tuned until a test passes. Examples from the file: the `H` tolerance is the production integrator's own per-step drift bound (`KS_H_TOL`). The RK4 order test expects an error ratio of 16. The weak-field test allows the first omitted series term plus the leading finite-distance term. The fp32 checks scale with the size of the terms being cancelled.

### TDR rule

Windows resets the GPU if a single submission runs longer than about 2 s (TDR). Keep every test dispatch well under that. A weak-field ray started 1e5 M away once lost the device; 2e4 M is fine. Tests that need several distances use one dispatch per distance. After a device loss, `vkAllocateDescriptorSets` errors in later tests are only fallout from the first failure.

## Image-level shadow check: `Tests/shadow_check.py`

This script exercises everything between the camera and the image: ray generation, the observer, the fp64 integrator and the tile renderer. It writes a one-key timeline JSON for each case and renders a 512x512 draft still headless (`--render-still ... --timeline ... --time 0 --size 512x512 --draft`) with disk, star, object and sun off. It then reads the `hitMask.Y` channel of the EXR and measures the shadow, comparing against closed-form results at a finite observer distance:

| Case | Setup | Reference |
|---|---|---|
| A | Schwarzschild, hovering observer, r0 = 30 M | `sin(alpha) = sqrt(27) M / r0 * sqrt(1 - 2M/r0)` |
| B | Schwarzschild, default slice-normal observer, r0 = 30 M | case A aberrated by the inward speed `v = 2M/r0` |
| C | Kerr a = 0.9, hovering, on the spin axis, r0 = 25 M | circular shadow from the `L_z = 0` spherical photon orbit |
| D | Kerr a = 0.9, hovering (ZAMO), equatorial, r0 = 25 M | angular width from the prograde and retrograde circular photon orbits |

Each case must be within 0.4 %. Usage: `python shadow_check.py [path/to/BlackHoleRenderer]`; the default path is `../build/bin/Release/BlackHoleRenderer.exe` relative to the script. Exit code 0 means all pass. It needs a GPU, Python with `OpenEXR` and `numpy`, and the same GPU rules as above.

## Comparing renders

Final renders are not bit-reproducible from run to run: a few whole 64x8 trace units can differ by about 1e-4 relative. An 8-bit PNG diff hides this, so compare renders on their EXR channels (for example with Python OpenEXR), against several baseline runs, not one. `closestR.Y` is the most sensitive channel. The `raw` layer is the linear render. The `hitMask`, `stepCount`, `ssaaCount` and `escapeDir` layers help explain a difference. See [Headless-Rendering](Headless-Rendering.md) for producing the EXRs.

## Adding a test

**CPU test.** Add a `Tests/TestSomething.cpp` with `TEST(Suite, Name)` cases and list it in `add_executable(BlackHoleTests ...)` in `Tests/CMakeLists.txt`. Physics and app logic that should be testable belongs in code with no GPU or GUI dependency. `FarTier.h`, `FlightModel`, `Timeline` and `Units.h` are written that way for this reason.

**GPU shader test.**

1. Add a code to `Shaders/Tests/TestCodes.hlsli`.
2. Add a branch to `Shaders/Tests/ShaderTests.hlsl` that calls the shipped function and writes its results to `o0..o7`. The fp32 build follows automatically.
3. In `Tests/TestGpuShaders.cpp`, start the test with `REQUIRE_GPU();`, build the input cases, run them with `GpuContext::Get().Run(TEST_..., in, /*f32=*/false)`, and compare against a reference written independently in the test.
4. Justify each tolerance in a comment (physics or convergence order). Keep each dispatch far below the TDR limit.

A new shader binding in a production pass also needs care with reflection: see [Architecture](Architecture.md) on unused bindings.
