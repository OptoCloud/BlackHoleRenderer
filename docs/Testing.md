# Testing

The renderer has one test executable, `BlackHoleTests` (GoogleTest), plus a script that checks rendered images against closed-form results. This page covers how to run them, what is tested, how the GPU shader harness works, and how to add tests. For building, see [Building](Building.md). For the physics being tested, see [Physics](Physics.md).

## Running

From the bin directory (`build/bin/<Config>/` with multi-config generators such as Visual Studio, `build/bin/` with single-config ones):

```
BlackHoleTests                                  # everything
BlackHoleTests --gtest_filter=-Gpu*             # CPU only (excludes GpuShaders, GpuShadersF32, GpuPost)
BlackHoleTests --gtest_filter=GpuShaders*       # GPU shader harness only
BlackHoleTests --gtest_filter=Timeline.*        # one suite
```

Through ctest, from the repository root:

```
ctest --test-dir build -C Release --output-on-failure
ctest --test-dir build -C Release -E Gpu             # CPU only
ctest --test-dir build -C Release -R FarTier         # select by regex
```

Do not run the GPU suites while a long render is using the same GPU. They compete for the device, and a watchdog reset takes the render down too. With a multi-config generator, a `RelWithDebInfo` build can run the CPU-only tests from `build/bin/RelWithDebInfo/` during a Release render without touching the running executable (see [Building](Building.md#building-while-a-render-is-running)).

## BlackHoleTests

`Tests/CMakeLists.txt` builds the files listed in `add_executable(BlackHoleTests ...)` into one executable linked with `GTest::gtest_main`, and registers each test with ctest through `gtest_discover_tests`. Besides the libraries it links `AppCore` (the GUI-free part of the app: `Timeline`, `FlightModel`, `UserSettings`, `UiShell`, `PlaybackStrip`, the state functions in `Source/App/State/`). The binary depends on the `Shaders` target and reads the compiled `.spv` files from the build tree (`build/Shaders/`), so it runs from any bin directory.

### Suites

| Suite | File | What it checks | Needs |
|---|---|---|---|
| `KerrSchild`, `OuterHorizon`, `IscoRadius`, `InfluenceRadius` | TestKerrSchild.cpp, TestBlackHoleParams.cpp | CPU metric, inverse, analytic derivatives against finite differences; horizon, ISCO and influence radius | CPU |
| `GeodesicKS`, `AdaptiveStep` | TestGeodesicKS.cpp, TestAdaptiveStep.cpp | CPU Hamiltonian integration and the step heuristic | CPU |
| `Tetrad`, `Camera` | TestTetrad.cpp, TestCamera.cpp | Observers, tetrads, camera rays, camera pose | CPU |
| `Particle`, `Ship`, `FlightModel` | TestParticle.cpp, TestShip.cpp, TestFlightModel.cpp | Timelike geodesics, the flight-mode ship and its controller | CPU |
| `ToGpu`, `CompanionStar`, `SceneObject` | TestBlackHoleParams.cpp | Parameter packing into the GPU uniform buffer, star and object placement limits | CPU |
| `BlackbodyToRGB`, `Half` | TestMath.cpp | Colour and half-float helpers | CPU |
| `PostProcessCore`, `CpuPostProcessTest`, `LensBloom`, `LensDirt`, `LensFlareModel`, `LensFlareEmitters`, `ImageGhosts`, `CameraRealism`, `CameraStressTest`, `CameraGlitch`, `PhysicalGlitch`, `PostSettingsJson` | TestPostProcess.cpp | The CPU post-processing grade and its JSON | CPU |
| `PostEffects` | TestPostEffects.cpp | The post effect system: drivers, responses, one-time events, the resolved grade | CPU |
| `Vhs` | TestVhs.cpp | The VHS record and playback chain, measured on its output (bandwidths, noise, head switch, dropouts, determinism); `BHR_VHS_DIAG=1` prints the numbers | CPU |
| `HiddenAreaMask` | TestHiddenAreaMask.cpp | The VR hidden-area rasteriser: exact pixel-centre counts for a triangle (both windings, flipped), coverage of the simulated mesh against its triangle area within the edge-pixel bound, the two eyes mirrored | CPU |
| `SkyGen` | TestSkyGen.cpp | The procedural star catalog | CPU |
| `MeshBvh` | TestMeshBvh.cpp | Mesh BVH segment queries against brute force | CPU |
| `Timeline` | TestTimeline.cpp | Keys, interpolation, JSON round trip, telemetry | CPU |
| `PlaybackStrip` | TestPlaybackStrip.cpp | The timeline playback strip layout and key names | CPU |
| `FarTier` | TestFarTier.cpp | Distance-tier thresholds, mass scaling, hysteresis, culling | CPU |
| `WeakFieldKerr` | TestWeakFieldKerr.cpp | The far-field bending (`Shaders/BlackHole/WeakFieldKerr.hlsli`, compiled as float C++) against the double precision integrator: exact Schwarzschild bending at any observer distance, the spin error inside the envelope `WeakFieldModelError`, the radius `WeakFieldAutoB` delivering its tolerance at headset and desktop pixel sizes, the gain over the old series | CPU |
| `WeakFieldGate` | TestWeakFieldGate.cpp | The weak-field shortcut's gate on rays heading away from the hole: the orbit's own impact parameter on both sides of the closest approach, against the integrator; non-finite results refused | CPU |
| `AtmoMath`, `AtmoReference`, `AtmoDerive`, `AtmoSunset`, `AtmoReduction` | TestAtmosphereReference.cpp, TestAtmosphereDerive.cpp | The planet atmosphere's CPU reference against closed forms (exponential and Chapman depths, phase normalisation, furnace identity, photon budget, Monte Carlo against single scattering), the parameter model against published values (Rayleigh depth, US standard atmosphere, ozone column, Koschmieder visibility), sunset colours; `AtmoReduction` only with `BHR_ATMO_V12=1` | CPU |
| `Units`, `Env`, `ThreadPool` | TestUnits.cpp, TestEnv.cpp, TestThreadPool.cpp | Display units, environment parsing, the worker pool | CPU |
| `OutputDither` | TestOutputDither.cpp | The output dither noise (triangular, centred), the sRGB code round trip, and the dithered 8-bit PNG conversion: strength 0 bit-identical to plain rounding, unbiased, banding broken up | CPU |
| `JsonRoundTrip` | TestJsonRoundTrip.cpp | Every saved field of the params JSON (timelines, presets, scenarios) and of the post grade JSON (settings, scenarios) survives a write and a read with a non-default value; keys missing from an older file keep their defaults; the params table covers every member of `BlackHoleParams` except the runtime-only ones | CPU |
| `DisplayEncode` | TestDisplayEncode.cpp | The output encode header shared with HLSL: golden PQ codes, PQ against the double-precision closed form, round trips within the derived float bound, the Rec.709 to Rec.2020 matrix keeps white, the headroom curve at H = 1 is Reinhard bit for bit, the 10-bit store survives both float-to-UNORM roundings, the UI composed in nits | CPU |
| `ToneMapHeadroom` | TestToneMapHeadroom.cpp | The tone map operators with a display headroom: h <= 1 is the plain operator bit for bit, Reinhard is x / (1 + x / h), ACES and AgX keep their look and rise above their shoulder, None is unchanged | CPU |
| `DisplaySettings` | TestDisplaySettings.cpp | The desktop output settings: dither auto runs on 8-bit outputs only, paper white and peak from the setting or the monitor, environment overrides, names, an old settings file keeps the defaults | CPU |
| `UserSettings` | TestUserSettings.cpp | `user/settings.json`: missing, malformed, unknown and out-of-range keys, atomic write, save debounce | CPU |
| `UiShell` | TestUiShell.cpp | The GUI state machine (Escape, Tab, when the playback strip and timeline dock show) | CPU |
| `GuiLayout` | TestGuiLayout.cpp | The app's ImGui panels laid out offscreen at real window sizes (no window, nothing drawn) | CPU |
| `ShaderReflection` | TestShaderReflection.cpp | Reflected bindings and push-constant sizes of the sky-bake shaders | compiled shaders, no GPU; skips a shader that was not built |
| `GpuShaders`, `GpuShadersF32` | TestGpuShaders.cpp, TestGpuIntegrator.cpp, TestGpuNearStars.cpp, TestGpuReconstruct.cpp, TestGpuWeakField.cpp, TestGpuWeakFieldGate.cpp, TestGpuJacobian.cpp, TestGpuSamples.cpp | The shipped HLSL on the GPU, fp64 and fp32 ([below](#the-gpu-shader-harness)) | GPU |
| `GpuSkyCost` | TestGpuSkyCost.cpp | Not a check: with `BHR_SKY_COST=1` prints the GPU time of `StarfieldSky` per 1080p frame by part (variants `Shaders/Tests/SkyCost*.hlsl` compile parts out with `SF_COST_*` macros), over gamma, look angle and observer position; `BHR_SKY_COST_STRIDE` subsamples. Skipped otherwise | GPU |
| `GpuDisplay` | TestGpuDisplay.cpp | The display pass with headroom 1 bit-identical to its old source (`Shaders/Tests/PreviewDisplayGolden.hlsl`) and the headroom curve against the closed form; the output encode pass (`Composite/OutputEncode*.hlsl`) against the CPU header for 10-bit and fp16 sRGB, scRGB, HDR10 and the swapped A2R10G10B10 layout; HDR10 golden codes; the UI layer composed at its white level | GPU |
| `GpuPost` | TestGpuPost.cpp | The GPU post chain against the CPU grade (drift of at most two half-float steps), the preview display pass against the closed-form exposure and Reinhard (one half-float step), the output dither (off is bit-identical; on lands on 8-bit sRGB codes within 1.5 steps, unbiased, mean run of one code at most 2.46 px on a gradient; deterministic per seed; same codes as the CPU twin), and its cost at 1280 x 720 | GPU |
| `Golden` | TestGolden.cpp | The golden-image compare library on synthetic images: metric values against closed forms, injected run-to-run noise at the measured level passes, injected local defects, scale errors, non-finite pixels and count mismatches fail, derived tolerances and their JSON | CPU |
| `ExrWriter`, `RenderExr` | TestExrWriter.cpp, TestRenderExr.cpp | The multi-part EXR writer and reader: part order and names, channel names, types and values round-tripped, typed attributes and chromaticities, the atomic write and its error text, the golden reader's flat view; the full render's layout (beauty and data parts, untraced pixels, metadata as typed attributes) | CPU |
| `ExportMetadata` | TestExportMetadata.cpp | The EXR metadata blocks: the camera observer against the renderer's rule, speed and gamma against the hovering and slice-normal observers in closed form, the hover gravity, forces and time | CPU |
| `ColorSpace`, `IccProfile`, `ImageWrite` | TestColorSpace.cpp, TestImageWrite.cpp | Picture export: transfer curves against their standards (sRGB, PQ, HLG with its OOTF), primaries matrices from the chromaticities, every encoder's round trip, ICC profiles; the PNG 16, TIFF, JPEG XL (and AVIF when built with it) writers read back with their tags and values | CPU |
| `GpuGolden` | TestGpuGolden.cpp | Full renders of the scenes in `Tests/Golden` against their committed baselines ([below](#golden-images)); skipped without a device, the renderer executable or a baseline | GPU |

## CI

`.github/workflows/build.yml` ("Build") runs on pushes to `master` and pull requests that touch the code or the build files, on manual dispatch, and from the release workflow. Matrix: `ubuntu-24.04` and `windows-latest`. Each job installs the Vulkan SDK (1.4.370.0, from LunarG with a checksum check; LunarG prunes old versions, so this pin must move when it does), configures Release with Ninja through vcpkg with `-DCMAKE_GTEST_DISCOVER_TESTS_DISCOVERY_MODE=PRE_TEST`, builds, runs `ctest -C Release --output-on-failure` and builds the package with `cpack`. Three caches keep reruns fast: the vcpkg binary cache (dependencies), ccache (the project's own sources) and the Vulkan SDK. Actions are pinned to commit SHAs. Releases: [Building](Building.md#packages-and-releases). CUDA is not installed, so the optional CUDA particle backend is not built. The runners have no fp64-capable GPU, so the GPU suites skip there: they are run locally.

## The GPU shader harness

The renderer's physics runs as HLSL, so the tests run the shipped HLSL itself on a GPU rather than a C++ copy of it.

- **Kernels.** `Shaders/Tests/ShaderTests.hlsl` includes the production headers (`GeodesicKS.hlsl`, which pulls in `KerrSchildKS`, `CaptureKS`, `Disk`, `DiskVolume`, `DiskPattern`, `SceneObject`; plus `TetradKS.hlsl`, `WeakField.hlsl` and `SkyDoppler.hlsli`). It exposes one kernel per test case type, selected by a push constant (`TEST_*` in `Shaders/Tests/TestCodes.hlsli`, shared with the C++):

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
  | `TEST_WEAKFIELD` | `WeakFieldDeflectionCore` (`WeakFieldBendKerr`) |
  | `TEST_SKYDOPPLER` | `SkyDopplerKS`, the sky's frequency shift |
  | `TEST_STATICG` | `StaticEmitterRedshiftKS` (object and companion star surfaces) |
  | `TEST_DISKCROSS` | `IntegrateKS` with the thin disk, every step cap scaled and the crossing bisection count set |
  | `TEST_NEARSTAR` | `StarfieldSky` with the near-star buffer of `Universe/NearStars.h`, read by device address |
  | `TEST_REJECT` | `IntegrateKS` with the drift tolerance replaced (every retry rejected) and the step caps scaled |

  Each thread reads 4 `double4` inputs and writes up to 8 `double4` outputs. The buffers are always float64.
- **fp32.** `Shaders/Tests/ShaderTestsF32.hlsl` compiles the same kernels with `KS_FP32` and `double` redefined to `float`, exactly as the preview and VR tracer (`SparseTransportF32.hlsl`) is built. The `GpuShadersF32` tests use it.
- **Host.** `Tests/GpuHarness.h` creates a minimal headless Vulkan 1.3 compute context, dispatches a kernel over a batch of cases (`GpuContext::Get().Run(TEST_X, inputs, f32)`), and checks the outputs.
- **Independent references.** The expected values are written out in the test files and `Tests/GpuHarness.h` from scratch (a separate Kerr-Schild metric, the radial potential, the Bardeen circular-orbit redshift, the weak-field series). They do not reuse `Source/Physics`, so a bug shared by the CPU and GPU ports cannot hide.

What it covers:

- metric, Hamiltonian and force against the reference, the force against a finite-difference gradient of `H`;
- camera rays: null, unit frequency for the local observer, past-directed and aimed, angles preserved at every mass scale; the hovering observer hovers with zero angular momentum; the camera follows a supplied 4-velocity; a moving camera sees relativistic aberration and Doppler, also at extreme Lorentz factors;
- the tetrad is orthonormal;
- RK4 conserves `H = 0`, `E`, `L_z` and the Carter constant, and is fourth order (error ratios of about 16 per step halving); the integrator does not depend on the momentum scale;
- integrator capture versus escape against the radial potential; the capture shortcut has no false positives;
- the thin-disk crossing radius and redshift converge at fourth order as the step caps shrink (ratios of successive differences near 16), and the renderer's 10 bisections stay within 2^-11 of a step of the root;
- the preview's sparse fill takes traced pixels as they are, gathers nearby ones and fills larger holes from the nearest traced ring;
- every generated near star is read from its buffer where it is, with its flux, once;
- a step whose every retry is rejected keeps the smallest one and the ray goes on;
- weak-field deflection to second order and the frame-dragging asymmetry; the weak-field shortcut against the integrator, inside the model envelope `WeakFieldModelError`; the shortcut kernel against its C++ port (`Tests/TestGpuWeakField.cpp`); the escape direction independent of the escape radius;
- disk redshift against the closed form; the redshift of a static emitter against the Kerr `g_tt`; the sky Doppler shift turns a blackbody into the blackbody at `g T`;
- `SqrtKS` and `KerrRadiusKS` accuracy;
- fp32: camera rays null and unit frequency; the fp32 integrator agrees with fp64 (same outcome, and the same sky direction to a fraction of a pixel for escaped rays, away from the critical impact parameter); capture, escape direction, weak-field shortcut, momentum scale and extreme-Lorentz-factor Doppler as in fp64.

### Device selection and skips

The harness takes the first device with Vulkan 1.3 and `shaderFloat64`, discrete GPUs first. `BHR_TEST_GPU=<substring>` picks a device by name (for example `llvmpipe` for Mesa's CPU Vulkan driver). Without a usable device every GPU test is **skipped** with the reason, not failed. `GpuShaders.DeviceReport` prints the device used. `GpuPost` selects its device the same way.

### Tolerances

Tolerances must follow from physics or convergence order, never be tuned until a test passes. Examples from the file: the `H` tolerance is the production integrator's own per-step drift bound (`KS_H_TOL`). The RK4 order test expects an error ratio of 16. The weak-field tests allow the model envelope measured against the integrator (`WeakFieldModelError`), the integrator's own escape-sphere tail and the rounding of a float direction. The fp32 checks scale with the size of the terms being cancelled.

### TDR rule

Windows resets the GPU if a single submission runs longer than about 2 s (TDR). Keep every test dispatch well under that. A weak-field ray started 1e5 M away once lost the device; 2e4 M is fine. Tests that need several distances use one dispatch per distance. After a device loss, `vkAllocateDescriptorSets` errors in later tests are only fallout from the first failure: fix that one.

## Golden images

Full renders are not bit reproducible (a few whole 64x8 trace units differ by about 1e-4 relative from run to run), so a golden check is statistical, per EXR channel, with tolerances measured from that noise. The method lives in `Source/Assets/GoldenCompare.h` (pure CPU, unit tested by `Golden.*`); `Source/Assets/ExrReader.h` loads every channel of an EXR; `GoldenTool` (`Source/Tools`) and `tools/golden.py` are the command line.

**Scenes.** `Tests/Golden/scenes.json` lists them and the render size (160x96): `disk`, `photon_ring` (disk with ring gain, narrow field), `starfield` (lensed procedural starfield, no disk, sky exposure 0 so the stars show: at the realistic -22 EV the beauty is black), `spin_high` and `spin_zero` (the same view at a = 0.998 and a = 0). Each has a timeline (`<scene>.timeline.json`), a baseline EXR (`<scene>.exr`, Git LFS, a few hundred KB) and its tolerances (`<scene>.tol.json`, which also record the device they were measured on). A scene takes a few seconds, far below the TDR limit.

**Channels.** Every channel of both parts of the render's EXR ([Image export](Image-Export.md)) is judged on its own: the beauty `R G B` (half), the float32 layers `closestR.Z` and `escapeDir.X .Y .Z`, and the ids and counts `hit.id`, `hit.maxed`, `samples.count` (compared as equal or not). The step count `steps.count` is compared statistically: it is a diagnostic that a 1e-4 change of a ray moves by a step, so both images are reduced to 16x16 tile means and a tile fails when its mean moves by more than the noise bound (one step per pixel plus four pixels by their whole count). `GpuGolden` also checks the data semantics on every render: an absorbed centre ray's `closestR.Z` is the horizon radius of the metadata, an escaped one's `escapeDir` is a unit vector to float32 rounding, and any other pixel has none.

**Metrics** (per channel; error `e = |a-b| / (max(|a|,|b|) + floor)`, floor = 1e-3 of the channel's mean magnitude so black stays stable; for the ids and counts `e` is 0 or 1):

| Metric | What it catches |
|---|---|
| `l1`, `l2` | whole-image drift (mean and RMS of `e`) |
| `p999`, `maxErr` | a tail of bad pixels, the single worst pixel |
| `grossFrac` | fraction of pixels more than 5 % off |
| `tileMean`, `tileGross` | the worst 16x16 tile: a small wrong region that the image averages hide (`tileMean` over the pixels that are not gross, `tileGross` counts the gross ones); the report names the tile |
| `nonFinite` | pixels that are NaN or infinite in one image and not the other (limit is exactly 0) |

**Tolerances.** `GoldenTool tolerances` renders nothing; it takes N renders of one scene (at least 5, so 10 pairs), computes every metric for every pair, takes the worst per channel and multiplies by a margin of 4. The limit is never below the noise floor (`NoiseFloor` in `GoldenCompare.h`), which `GoldenTool compare` and the test also apply to the committed limits: the stored precision (one half step, 2^-10, for half channels) and the documented run-to-run noise, a perturbed trace unit moving values by 1e-4 relative (4e-4 with the margin for float layers) and up to four pixels per image and per tile on the other side of an edge (any error: they count in `grossFrac`, `tileGross`, `l1`, `maxErr`). Nothing is tuned until a test passes; to tighten or loosen, change the margin or the number of runs and regenerate. Consequence: colour noise below 1e-3 relative is invisible to the check by design (the half float step), while a 2 % scale error, a 12x12 region 4 % off, a moved edge, ten per cent more integrator steps or a NaN fail. At 160x96 on the RTX 4090 the five renders of every scene were identical (observed noise 0), so the committed limits are the noise floors. `bless` refuses a first render with NaN or infinite colour (`--allow-nonfinite` keeps it).

**Device.** Tolerances belong to the GPU they were measured on (`device` in the `.tol.json`, `job.gpu` in the render's metadata). On another GPU `GpuGolden` is skipped and `golden.py check` prints `SKIP` (GoldenTool exit code 3) with a hint to re-bless there; a missing baseline is a failure.

**Commands** (GPU: not while a long render or a VR session runs; from the repository root after a Release build):

```
python tools/golden.py noise                 # render every scene 5 times, print the measured noise, write nothing
python tools/golden.py bless                 # regenerate baselines and tolerances (an intentional change only)
python tools/golden.py check [scene...]      # render once and compare (skips scenes blessed on another GPU)
BlackHoleTests --gtest_filter=GpuGolden*     # the same check as a test
GoldenTool compare base.exr new.exr --tol scene.tol.json
```

`bless` stores the first of its renders as the baseline and the tolerances from all of them; commit the `.exr` and `.tol.json` files together and say why the image changed.

## Image-level shadow check: `Tests/shadow_check.py`

This script exercises everything between the camera and the image: ray generation, the observer, the fp64 integrator and the tile renderer. It writes a one-key timeline JSON for each case and renders a 512x512 draft still headless (`--render-still ... --timeline ... --time 0 --size 512x512 --draft`) with disk, star, object and sun off. It then reads the `hit.id` channel of the EXR's data part and measures the shadow, comparing against closed-form results at a finite observer distance:

| Case | Setup | Reference |
|---|---|---|
| A | Schwarzschild, hovering observer, r0 = 30 M | `sin(alpha) = sqrt(27) M / r0 * sqrt(1 - 2M/r0)` |
| B | Schwarzschild, default slice-normal observer, r0 = 30 M | case A aberrated by the inward speed `v = 2M/r0` |
| C | Kerr a = 0.9, hovering, on the spin axis, r0 = 25 M | circular shadow from the `L_z = 0` spherical photon orbit |
| D | Kerr a = 0.9, hovering (ZAMO), equatorial, r0 = 25 M | angular width from the prograde and retrograde circular photon orbits |

Each case must be within 0.4 %. Usage: `python shadow_check.py [path/to/BlackHoleRenderer]`. The default path is `../build/bin/Release/BlackHoleRenderer.exe` relative to the script (a Windows multi-config build); elsewhere pass the path. The renderer runs with its own directory as the working directory. Exit code 0 means all pass. It needs a GPU, Python with `OpenEXR` and `numpy`, and the same GPU rules as above.

## Headless smoke render: `tools/smoke-render.sh`

A quick check that the whole app still renders: it runs `BlackHoleRenderer --no-startup --render-still <tmp>/smoke.exr --size 320x180 --draft` from the renderer's directory and passes when the renderer exits with code 0 and the EXR is larger than 1 KB. It does not look at the image; `shadow_check.py` above does that.

```
tools/smoke-render.sh                  # build/bin/Release/ or build/bin/, whichever exists
tools/smoke-render.sh path/to/BlackHoleRenderer
```

Exit code 0 = pass, 1 = fail (the log and the output folder are kept and their path printed), 2 = no renderer found. It runs in Git Bash and on Linux, needs a GPU, and follows the same GPU rules as the GPU suites. It takes about ten seconds.

Comparing two renders by hand: see [Headless rendering](Headless-Rendering.md#comparing-renders) (final renders are not bit-reproducible).

## Finding repeated code and math

Run the advisory scanner from the repository root with Python 3 and Git.

```
python tools/find-duplicates.py
python tools/find-duplicates.py --math --cross-file Source Shaders
python tools/find-duplicates.py --lines 6 --limit 30 Tests
```

The default scan looks for eight matching nontrivial lines in tracked C++, CUDA and
HLSL files, ignoring comments and whitespace within lines. The math scan matches
assignments and returns with at least three arithmetic operators, allowing renamed
operands. It preserves operand reuse, constants and order. It cannot prove algebraic
equivalence or check types, units, coordinate frames or rounding. Groups may overlap.
Check those details before extracting a helper. Keep independent test references
and frozen shader baselines separate from production implementations.

## Adding a test

**CPU test.** Add a `Tests/TestSomething.cpp` with `TEST(Suite, Name)` cases and list it in `add_executable(BlackHoleTests ...)` in `Tests/CMakeLists.txt`. Physics and app logic that should be testable belongs in code with no GPU or GUI dependency. `FarTier.h`, `FlightModel`, `Timeline`, `UiShell` and `Units.h` are written that way for this reason. Do not start a suite name with `Gpu` unless it needs a GPU: the CPU-only filter above relies on that prefix.

**GPU shader test.**

1. Add a code to `Shaders/Tests/TestCodes.hlsli`.
2. Add a branch to `Shaders/Tests/ShaderTests.hlsl` that calls the shipped function and writes its results to `o0..o7`. The fp32 build follows automatically.
3. In `Tests/TestGpuShaders.cpp`, start the test with `REQUIRE_GPU();`, build the input cases, run them with `GpuContext::Get().Run(TEST_..., in, /*f32=*/false)`, and compare against a reference written independently in the test.
4. Justify each tolerance in a comment (physics or convergence order). Keep each dispatch far below the TDR limit.

A new shader binding in a production pass also needs care with reflection: see [Shader conventions](Shader-Conventions.md#bindings).
