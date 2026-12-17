# FAQ

## The app opens on a menu and nothing renders

That is the main menu: nothing is traced while it shows. Pick CONTINUE, NEW or LOAD. For
scripted runs pass `--no-startup` (or set `BHR_NOSTARTUP=1`) to go straight to the view.
See [Running](Running.md).

## It exits at once with "Failed to open file: Shaders/..."

The compiled shaders are looked up relative to the working directory. Run the program
from its bin directory (for example `<repo>/build/bin/Release`), where
the build puts the `Shaders` folder. The exit code is 1 and the reason is in
`blackhole.log`. See [Building](Building.md).

## Configure fails with a generator error on Windows

Another CMake (for example one bundled with a different toolchain) is on the `PATH` and
does not know the Visual Studio 2026 generator. Use the CMake that ships with Visual
Studio 2026. See [Building](Building.md).

## Configure says DXC was not found

The HLSL compiler comes with the Vulkan SDK. Install the SDK and configure again;
without it the shaders are not compiled.

## Does it need CUDA?

No. The renderer and the PostProcessor are Vulkan and CPU only. CUDA is optional and only
used by the ParticleLab tool.

## The preview and the final render look slightly different

The progressive preview (and VR) trace in fp32 and use a closed-form far field for rays
that pass far from the hole; the full render traces every ray in fp64 with
supersampling on edges. Small differences near the photon ring and the horizon are
expected. `BHR_PREVIEW_FP64=1` puts the preview on fp64 for comparison.

## The GPU stopped with "DEVICE LOST"

The log line says "DEVICE LOST, most likely a GPU watchdog timeout (TDR)". On Windows a
single GPU submission that runs longer than about 2 s is killed. The full render is cut
into submissions sized to a time budget; the GUI caps the job budget at 1000 ms and the
headless default is 400 ms. Lower `--budget` if it still happens. A headless job that
loses the device exits with code 2. See [Headless rendering](Headless-Rendering.md).

## Which GPU does it use?

The first device the Vulkan loader reports (its name is logged as `GPU: ...` at start).
The renderer has no switch to pick another one. It needs Vulkan 1.3 with `shaderFloat64`
and `shaderInt64`, and stops with "GPU does not support shaderFloat64" otherwise. The
GPU tests and `PostProcessor --gpu` choose their own device (`BHR_TEST_GPU`, `BHR_GPU`;
see [Environment variables](Environment-Variables.md)).

## Two renders of the same scene compare as identical PNGs but differ as EXRs

Expected: final renders are not bit-reproducible, and 8-bit PNGs hide the small
differences. Compare EXR channels against several baselines; see
[Headless rendering](Headless-Rendering.md#comparing-renders).

## The GPU tests are skipped

The GPU shader tests need a Vulkan 1.3 device with fp64 shader support
(`shaderFloat64`). Without one they report a skip with the reason instead of failing.
`BHR_TEST_GPU=<name substring>` picks a specific device. See [Testing](Testing.md).

## Where are my screenshots, renders and settings?

Relative to the working directory: screenshots in `screenshots/`, GUI renders in
`renders/`, settings, key bindings and sessions in `user/`, the scheduler calibration in
`calibration.json`, and the log in `blackhole.log` (overwritten on every start that opens
a window). See
[Running](Running.md).

## Why does the graded image never replace the render?

By design. Post-processing writes a new file (a graded picture, or an EXR that carries the
input through with the grade in its header); the raw linear render is always kept, and the PostProcessor refuses to overwrite its input. See
[Post-processing](Post-Processing.md).

## Why are the stars invisible next to the disk?

The default night-sky exposure is realistic (-22 EV): next to a correctly exposed disk
the stars are far too faint to show, as in real photographs. Raise "Night-sky exposure"
on the Sky page toward 0 for a cinematic look. See [Sky and starfield](Sky-and-Starfield.md).

