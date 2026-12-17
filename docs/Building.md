# Building

All paths below are relative to the repository root, which is also the CMake project
root.

## Quick start

```
cmake --preset default
cmake --build build --config Release --parallel
```

Without presets:

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Release --parallel
```

The first configure builds every dependency through vcpkg and takes a while. Then run
the programs from the bin directory (see [Outputs](#outputs)).

## Requirements

- A C++20 compiler (MSVC on Windows, GCC or Clang on Linux).
- CMake 3.25 or newer (the presets file is version 6).
- The Vulkan SDK. The shader compiler DXC is looked up on `PATH` and in
  `$VULKAN_SDK/Bin`. Without DXC the configure step only warns ("shader compilation
  disabled"), but the app cannot run without its compiled shaders, so treat DXC as
  required.
- vcpkg, with the `VCPKG_ROOT` environment variable pointing at it.
- A GPU with Vulkan 1.3 and the `shaderFloat64` and `shaderInt64` features. The app uses
  the first device the Vulkan loader reports and stops with "GPU does not support
  shaderFloat64" (or `shaderInt64`) if it lacks them. The GPU tests pick their own device
  (see [Testing](Testing.md#device-selection-and-skips)).
- Optional: the CUDA toolkit (see [CUDA](#cuda-optional)).

## Dependencies (vcpkg manifest mode)

`vcpkg.json` lists everything; vcpkg builds it on the first configure. Also used:
`vcpkg-configuration.json` (registry baseline) and the `vcpkg-overlay/` ports.

glfw3, glm, imgui (glfw and vulkan bindings, docking, freetype), implot,
vulkan-memory-allocator, vk-bootstrap, spirv-reflect, spdlog, nlohmann-json, tinygltf,
stb, gtest, openexr, nativefiledialog-extended, openvr, cli11 (command-line parsing; header-only,
so only the `.cpp` files that parse include `<CLI/CLI.hpp>`).
Picture export codecs: libpng, tiff (only the `zip` feature: Deflate, no JPEG or WebP),
libjxl, and with the manifest feature `avif` libavif with the aom encoder (optional: aom makes
the first dependency build much longer; see the `avif` preset below).

Linux builds prefer the system `libvulkan` in `/usr/lib/<architecture>` (for example
`/usr/lib/x86_64-linux-gnu`), `/usr/lib64` or `/usr/lib`. Otherwise the build links
the loader found by `find_package(Vulkan)`.

## Presets

`CMakePresets.json` has these configure presets and matching build presets for the first three:

| Preset | Build directory | Build type |
|---|---|---|
| `default` | `build/` | Release (multi-config generators pick per build) |
| `debug` | `build/` | Debug |
| `release` | `build/` | Release |
| `avif` | `build-avif/` | Release; adds the vcpkg feature `avif` (libavif with aom) and `BHR_EXPORT_AVIF=ON`, the AVIF picture writer |

All of them use `$env{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake` as the toolchain file
and write `compile_commands.json`. Build the `avif` one with `cmake --build build-avif --config Release --parallel`. The first three share one build directory: the build type only
matters for single-config generators (Ninja, Makefiles), and switching between `debug`
and `release` reconfigures the same `build/`.

## Windows

- The project is developed with the Visual Studio 2026 toolchain (generator
  "Visual Studio 18 2026", a multi-config generator). CI builds on GitHub's
  `windows-latest` image with its default Visual Studio.
- Use the CMake that ships with Visual Studio 2026 (under the VS install,
  `Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe`), or any CMake new
  enough to know that generator. An older standalone CMake (for example one bundled with
  another SDK and found first on `PATH`) fails on a build directory configured for VS
  2026 with:
  `could not create CMAKE_GENERATOR "Visual Studio 18 2026"`.
- Pass `--parallel` to `cmake --build`; do not hand raw MSBuild flags such as `/m`.

## Linux

CI builds and tests on `ubuntu-24.04` with Vulkan SDK 1.4.370.0. The system packages it
installs (needed by the vcpkg ports for GLFW and GL):

```
sudo apt-get install -y --no-install-recommends \
  pkg-config autoconf autoconf-archive automake libtool-bin libltdl-dev \
  libgl1-mesa-dev libglu1-mesa-dev \
  libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libxext-dev \
  libwayland-dev libxkbcommon-dev wayland-protocols extra-cmake-modules
```

CI configure line (Ninja, Release, ccache):

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" \
  -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache \
  -DCMAKE_GTEST_DISCOVER_TESTS_DISCOVERY_MODE=PRE_TEST
cmake --build build --config Release --parallel
```

## CUDA (optional)

CUDA is used only by ParticleLab's SPH particle backend. Without a CUDA compiler the
configure step says so and ParticleLab uses its CPU path. The renderer, the
post-processing and the tests do not use CUDA. With some toolkit and MSVC versions nvcc
crashes on Debug builds of the CUDA targets; build them in Release.

## Build options

| Option | Default | Effect |
|---|---|---|
| `BHR_NO_DEBUG_LAYERS` | `OFF` | Compiles out the debug and auxiliary channels on the host side (hit mask, step count, closest approach, SSAA count, escape direction). Saved EXRs then hold the beauty (and the grade, if any) only. |

## What gets built

| Target | What it is |
|---|---|
| `BlackHoleRenderer` | The application ([Running](Running.md)). |
| `BlackHoleTests` | The GTest suite ([Testing](Testing.md)). |
| `PostProcessor` | Command-line grade of an EXR or an EXR sequence ([Post-processing](Post-Processing.md)). |
| `FlareLab` | Interactive lens-flare tuning tool on synthetic scenes. |
| `ParticleLab` | Interactive GR particle simulator. |
| `SkyPreview` | CPU look-dev tool for the procedural sky ([Sky and starfield](Sky-and-Starfield.md)). |
| `Shaders` | Compiles every HLSL entry point to SPIR-V (a dependency of the programs that load shaders). |

## Outputs

- Multi-config generators (Visual Studio): `build/bin/<Config>/`, for example
  `build/bin/Release/`.
- Single-config generators (Ninja, Makefiles): `build/bin/`.
- Shaders are compiled to `build/Shaders/` and staged in `<bin dir>/Shaders/` by
  `ShadersCopy`. This runs even without a relink, replaces changed files and removes
  obsolete SPIR-V files. Use `python3 tools/check-shader-staging.py` with
  Ninja and DXC to check incremental builds in a temporary project. `Assets/Menu` (the main-menu background) is copied to
  `<bin dir>/Assets/Menu`.

**Run the programs from the bin directory.** Shaders are loaded from `Shaders/...`
relative to the current working directory; started from anywhere else the app fails
with "Failed to open file: Shaders/...". Settings, logs and output folders are also
written relative to the working directory (see [Running](Running.md)).

## File size limits

`tools/check-file-size.sh` fails when a tracked file grows past its line limit: 600 for
`Source/` (`.cpp .h .cu .cuh`) and `Shaders/` (`.hlsl .hlsli`), 1000 for `Tests/`
(`.cpp .h`). Files that were already larger are listed in `tools/file-size-baseline.txt`
and may not grow; after splitting one, `tools/check-file-size.sh --update` lowers or drops
its entry. `--list` prints every file over its limit. A file can opt out with a
`bhr-size-exempt: <reason>` comment in its first 5 lines. CI runs the check before the
builds. `tools/install-hooks.sh` installs a pre-commit hook that runs it; a pre-commit hook
that was already installed moves to `.git/hooks/pre-commit.d/` and keeps running after it.

## Include rules

`tools/check-includes.sh` keeps the heavy headers out of the files that do not need them:
`App/Application.h` is included only by `.cpp` files under `Source/App/`; headers use
`<nlohmann/json_fwd.hpp>` and only `.cpp` files include `<nlohmann/json.hpp>`; `<imgui.h>`
is included only under `Source/UI/`, `Source/App/Ui/`, `Source/FlareLab/` and
`Source/ParticleLab/`. Files that broke a rule when the check came in are listed in
`tools/include-allowlist.txt`, which may only shrink (`--update` drops entries that no longer
break a rule; `--list` prints every violation). CI runs it next to the size check and the
pre-commit hook runs it after the size check.

## Layer rules

`tools/check-layers.sh` gives every `Source/` folder a layer (the table at the top of the
script; `--table` prints it, [Architecture](Architecture.md#layers) explains it) and fails
when a file includes a header of a folder on a higher layer, when a CPU folder includes a GPU
(Vulkan) folder, or when a header has a `using namespace` directive or an anonymous
namespace. A folder missing from the table fails outright. The violations present when the
check came in are listed in `tools/layer-allowlist.txt` (rule, file, included header), which
may only shrink (`--update`, `--list` as above). CI and the pre-commit hook run it after the
include check.

## Modern C++ counts and clang-tidy

`tools/check-modern.sh` counts C-style code in `Source/` (`.h .hpp .cpp`; CUDA and `Tests/`
are not counted), with comments and literals stripped: C-style casts, raw `new` / `delete`,
the `sprintf` family, C arrays declared as members or locals, `#define`s other than include
guards, plain `enum`, `typedef`, and `Destroy` / `Shutdown` functions declared in a header
that also declares a `Create` / `Init` (explicit release instead of RAII). The counts per
category are in `tools/modern-baseline.txt` and may only go down: the check fails when one
rises, and `--update` lowers the baseline after a cleanup (it never raises it). `--list
<category>` shows the files. Some hits stay on purpose (GPU-mirrored structs and the
HLSL-shared headers keep C arrays; library switches stay `#define`s). CI and the pre-commit
hook run it after the layer check.

## ASCII text

`tools/check-ascii.sh` fails when a tracked text file under `Source/`, `Shaders/`, `Tests/`,
`docs/` or `tools/` contains an em-dash (U+2014) or an emoji. There is no baseline: replace the
character with a hyphen, comma or colon. CI and the pre-commit hook run it after the C-style
count check.

`.clang-tidy` holds a narrow advisory set (`modernize-use-nullptr`, `modernize-use-override`,
`modernize-use-using`, `google-readability-casting`, `readability-container-size-empty`).
The Linux CI job runs it after the tests on `Utils`, `Physics`, `Universe`, `View`,
`Renderer` and `Trace` with the Ninja build's `compile_commands.json`; it never fails the
job. Locally it needs a compile database, which the Visual Studio generator does not write:
configure a second tree with `-G Ninja` from a developer prompt, then
`clang-tidy -p <that tree> <file>`.

Related layering: `Utils` has no Vulkan (`VK_CHECK` is `Renderer/VkCheck.h`); the post
settings (`PostProcessCore/PostSettings.h`) carry no per-pixel code, which only
`PostKernels.h` brings in.

Pushes to master and pull requests run the repository checks even for documentation
changes. The Linux and Windows builds run for changes to build inputs, manual runs and releases.

## Packages and releases

`cmake/Packaging.cmake` holds the install rules: `BlackHoleRenderer` and `PostProcessor` with `Shaders/`, `Assets/Menu`, `licenses/` (vcpkg notices), `LICENSE` and `README.md` in one flat folder, plus the vcpkg DLLs on Windows. `cpack` builds the package from a configured and built tree:

```
cpack --config build/CPackConfig.cmake -C Release   # build/package/BlackHoleRenderer-<version>-<system>.zip or .tar.gz
```

To cut a release, set the version in `project(BlackHoleRenderer VERSION X.Y.Z)` in `CMakeLists.txt` (and `version` in `vcpkg.json`), commit, then tag and push the tag:

```
git tag vX.Y.Z
git push origin vX.Y.Z
```

`.github/workflows/release.yml` checks that the tag matches both the CMake and vcpkg versions, runs the full build and tests on both platforms (`build.yml`), and publishes a GitHub release with the Windows `.zip`, the Linux `.tar.gz`, `SHA256SUMS.txt` and generated notes. The Linux package needs the system Vulkan loader (`libvulkan1`), and the Windows package needs a GPU driver that installs `vulkan-1.dll`.

## Shader build notes

- Include dependencies come from DXC: each shader is compiled twice, once with `-MF` to
  write its `#include` list as a depfile (`build/ShaderDeps/`), once to SPIR-V. Editing an
  include rebuilds only the shaders that include it (a VHS stage only `Post/PostVhs.spv`).
- Only single-config Debug builds compile shaders with `-Zi -Od`; every other build uses
  `-O3` (the `.spv` files are shared by all configurations of a multi-config build).
- There is no shader hot reload: an HLSL change needs a rebuild and a restart.
- Adding a shader and the HLSL rules: [Shader conventions](Shader-Conventions.md).

## Building while a render is running

A running executable locks its own file, so the link step for that configuration fails.
With a multi-config generator, keep working during a long Release render by building
another configuration:

```
cmake --build build --config RelWithDebInfo --parallel
```

Its executables and its copy of the shaders land in `build/bin/RelWithDebInfo/`, which
leaves the running `build/bin/Release/` executable and its `.spv` files untouched.
Rebuild Release after the render has finished. With a single-config generator all
configurations share `build/bin/`; use a second build directory instead.

## Common failures

| Symptom | Cause |
|---|---|
| `could not create CMAKE_GENERATOR "Visual Studio 18 2026"` | An older CMake is being used. Use the one bundled with VS 2026. |
| Configure warns that DXC was not found and shader compilation is disabled | Install the Vulkan SDK or set `VULKAN_SDK`, then reconfigure. |
| Toolchain file not found | `VCPKG_ROOT` is not set in the shell that runs CMake. |
| Linux: `libmount` fails with `curl operation failed with response code 404` for `mirrors.edge.kernel.org/.../util-linux-2.41.3.tar.xz` | That mirror no longer serves util-linux. Put the same file from `https://cdn.kernel.org/pub/linux/utils/util-linux/v2.41/util-linux-2.41.3.tar.xz` into vcpkg's downloads folder (`$VCPKG_ROOT/downloads`, or `$VCPKG_DOWNLOADS`) and configure again; vcpkg checks its hash. CI does the same. |
| Link error "cannot open file ... .exe" on Windows | That executable is running. Close it or build another configuration (see above). |
| App exits at start with "Failed to open file: Shaders/..." | Started outside the bin directory. |
| App exits with "GPU does not support shaderFloat64" | The first Vulkan device lacks fp64 shader support (see [Requirements](#requirements)). |

## CPU acceleration

Google Highway selects SIMD targets at runtime for bulk image conversion
in the post-processor, image exporter, GUI upload and sky cubemap upload.
Use `-DBHR_SIMD=OFF` to run the scalar pixel reference. The terrain switch
is independent. Turn both off for a build without Highway dispatch.

### Terrain acceleration

Configure with `cmake --preset default -DBHR_TERRAIN_SIMD=ON` to build
the experimental Google Highway path for continental terrain generation.
Rebuild PlanetPreview after changing this option. Highway selects a CPU
target at runtime. The rest of the program keeps its usual CPU baseline.
Use `-DBHR_TERRAIN_SIMD=OFF` (default) for the scalar GLM reference.
Use separate empty `--cache` directories when measuring cold generation.
Cached tiles skip noise evaluation. This flag does not change GPU shaders.
