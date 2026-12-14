# Building

All paths below are relative to the repository root, written `<repo>`. The project to
build is `<repo>/custom_renderer`.

## Requirements

- A C++20 compiler (MSVC on Windows, GCC or Clang on Linux).
- CMake 3.25 or newer (the presets file is version 6).
- The Vulkan SDK. The loader comes from the system (`find_package(Vulkan)`), and the
  shader compiler DXC is looked up on `PATH` and in `$VULKAN_SDK/Bin`. Without DXC the
  configure step only warns ("shader compilation disabled"), but the app cannot run
  without its compiled shaders, so treat DXC as required.
- vcpkg, with the `VCPKG_ROOT` environment variable pointing at it.
- A GPU with Vulkan 1.3. The full render traces in fp64, so a device with
  `shaderFloat64` is needed for it and for the GPU tests.
- Optional: the CUDA toolkit (see [CUDA](#cuda-optional)).

## Dependencies (vcpkg manifest mode)

`custom_renderer/vcpkg.json` lists everything; vcpkg builds it on the first configure
(this takes a while). Also used: `vcpkg-configuration.json` and the `vcpkg-overlay/`
ports.

glfw3, glm, imgui (glfw and vulkan bindings, docking, freetype), implot,
vulkan-memory-allocator, vk-bootstrap, spirv-reflect, spdlog, nlohmann-json, tinygltf,
stb, gtest, openexr, nativefiledialog-extended, openvr.

## Presets

`CMakePresets.json` has three configure presets and matching build presets:

| Preset | Build directory | Build type |
|---|---|---|
| `default` | `build/` | not set (multi-config generators pick per build) |
| `debug` | `build/` | Debug |
| `release` | `build/` | Release |

All three use `$env{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake` as the toolchain file.

## Typical build

```
cd <repo>/custom_renderer
cmake --preset default
cmake --build build --config Release --parallel
```

Without presets:

```
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Release --parallel
```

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

CI builds and tests on `ubuntu-24.04` with Vulkan SDK 1.3.296.0. The system packages it
installs (needed by the vcpkg ports for GLFW and GL):

```
sudo apt-get install -y --no-install-recommends \
  pkg-config autoconf autoconf-archive automake libtool-bin libltdl-dev \
  libgl1-mesa-dev libglu1-mesa-dev \
  libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libxext-dev \
  libwayland-dev libxkbcommon-dev wayland-protocols extra-cmake-modules
```

CI configure line (single-config, Release):

```
cmake -S custom_renderer -B custom_renderer/build -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" \
  -DCMAKE_GTEST_DISCOVER_TESTS_DISCOVERY_MODE=PRE_TEST
cmake --build custom_renderer/build --config Release --parallel
```

## CUDA (optional)

CUDA is used only by ParticleLab's SPH particle backend. Without a CUDA compiler the
configure step says so and ParticleLab uses its CPU path. The renderer, the
post-processing and the tests do not use CUDA. Known issue noted in `CMakeLists.txt`:
with some toolkit and MSVC versions nvcc can crash on Debug builds of the CUDA targets;
build those in Release.

## Build options

| Option | Default | Effect |
|---|---|---|
| `BHR_NO_DEBUG_LAYERS` | `OFF` | Compiles out the debug and auxiliary channels on the host side (hit mask, step count, closest approach, SSAA count, escape direction). Saved EXRs then hold the beauty (and the grade, if any) only. |

## What gets built

| Target | What it is |
|---|---|
| `BlackHoleRenderer` | The application ([Running](Running.md)). |
| `BlackHoleTests` | The GTest suite ([Testing](Testing.md)). |
| `PostProcessor` | Command-line grade of an EXR ([Post-processing](Post-Processing.md)). |
| `FlareLab` | Interactive lens-flare tuning tool on synthetic scenes. |
| `ParticleLab` | Interactive GR particle simulator. |
| `SkyPreview` | CPU look-dev tool for the procedural sky ([Sky and starfield](Sky-and-Starfield.md)). |

## Outputs

- Multi-config generators (Visual Studio): `build/bin/<Config>/`, for example
  `build/bin/Release/`.
- Single-config generators (Ninja, Makefiles): `build/bin/`.
- Shaders are compiled to `build/Shaders/` and copied after the build to
  `<bin dir>/Shaders/`. `Assets/Menu` (the main-menu background) is copied to
  `<bin dir>/Assets/Menu`.

**Run the programs from the bin directory.** Shaders are loaded from `Shaders/...`
relative to the current working directory; started from anywhere else the app fails
with "Failed to open file: Shaders/...". Settings, logs and output folders are also
written relative to the working directory (see [Running](Running.md)).

## Shader build notes

- Every shader depends on every `.hlsl` / `.hlsli` file, so editing an include rebuilds
  all shaders.
- Only single-config Debug builds compile shaders with `-Zi -Od`; every other build uses
  `-O3` (the `.spv` files are shared by all configurations of a multi-config build).
- There is no shader hot reload: an HLSL change needs a rebuild and a restart.

## Building while a render is running

A running executable locks its own file, so the link step for that configuration fails.
To keep working while a long Release render runs, build another configuration:

```
cmake --build build --config RelWithDebInfo --parallel
```

Its executables and its copy of the shaders land in `build/bin/RelWithDebInfo/`, which
leaves the running `build/bin/Release/` executable and its `.spv` files untouched.
Rebuild Release after the render has finished.

## Common failures

| Symptom | Cause |
|---|---|
| `could not create CMAKE_GENERATOR "Visual Studio 18 2026"` | An older CMake is being used. Use the one bundled with VS 2026. |
Configure warns that DXC was not found and shader compilation is disabled | Install the Vulkan SDK or set `VULKAN_SDK`, then reconfigure. |
| Toolchain file not found | `VCPKG_ROOT` is not set in the shell that runs CMake. |
| Link error "cannot open file ... .exe" on Windows | That executable is running. Close it or build another configuration (see above). |
| App exits at start with "Failed to open file: Shaders/..." | Started outside the bin directory. |
