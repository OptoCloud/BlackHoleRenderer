# AGENTS.md

Guide for coding agents (and humans in a hurry) working on this repository. `CLAUDE.md`
imports this file. Task recipes live in `.claude/skills/` (`build-renderer`, `run-tests`,
`render-still`, `add-shader`); they are plain Markdown and useful to any agent.

## What this is

A physically based renderer for a Kerr black hole: null geodesics traced on the GPU in
HLSL compute shaders (compiled to SPIR-V by DXC), a C++20 / Vulkan 1.3 host, vcpkg
dependencies, GoogleTest. Read, in this order as needed:
[Architecture](docs/Architecture.md), [Physics](docs/Physics.md),
[Shader conventions](docs/Shader-Conventions.md), [Building](docs/Building.md),
[Testing](docs/Testing.md), [Running](docs/Running.md),
[Headless rendering](docs/Headless-Rendering.md),
[Environment variables](docs/Environment-Variables.md). The code wins over any doc; fix
the doc when they disagree.

## Layout

```
CMakeLists.txt CMakePresets.json vcpkg.json vcpkg-configuration.json vcpkg-overlay/ cmake/
Source/   C++20 libraries, one folder each (App, BlackHole, Trace, Progressive, Renderer, Physics, PostProcess*, VR, UI, ...)
Shaders/  HLSL compute shaders, one folder per area (BlackHole, Progressive, Post, Tests, ...)
Tests/    BlackHoleTests (GTest) and the GPU shader harness
Assets/   runtime assets
docs/     documentation (GitHub-wiki style page names)
tools/    repository scripts (file size check, git hook installer)
```

Casing: code folders and files PascalCase (`Source/PostProcessCore/Vhs.cpp`), tool and meta
folders lowercase (`cmake/`, `docs/`), docs Title-Case-With-Hyphens
(`Headless-Rendering.md`), conventional root names (`README.md`, `CMakeLists.txt`).

## Physics and precision (short)

- Ingoing Cartesian Kerr-Schild coordinates, spin along +Z. There is no Boyer-Lindquist or
  Carter-constant path; do not add one.
- Geodesics: covariant-momentum Hamiltonian in `Shaders/BlackHole/GeodesicKS.hlsl` (metric
  `KerrSchildKS.hlsl`, observer tetrad `TetradKS.hlsl`).
- The full render traces in fp64. Preview and VR use an fp32 build of the same source
  (`Shaders/Progressive/SparseTransportF32.hlsl`); `BHR_PREVIEW_FP64=1` / `BHR_VR_FP64=1`
  switch them back. Write geodesic code so it compiles both ways.
- GPU integrator: RK4 with step caps. Adaptive Dormand-Prince exists only in the CPU
  reference (`Source/Physics/Geodesic.cpp`), which the tests use as ground truth.

## Build, run, test

- From the repository root: `cmake --preset default`, then
  `cmake --build build --config Release --parallel`. Pass `--parallel`, never raw MSBuild
  flags. Windows: the CMake bundled with Visual Studio 2026 ("Visual Studio 18 2026").
- CUDA targets (ParticleLab only, optional): `--config Release`; nvcc crashes on Debug.
- A running exe locks its own link step. Stop it only if you started it.
- Run from the bin dir (`build/bin/<Config>/` or `build/bin/`): shaders load from
  `Shaders/` relative to the working directory. No hot reload: rebuild after HLSL edits.
- The app opens on a main menu that renders nothing: pass `--no-startup` (or
  `BHR_NOSTARTUP=1`) for scripted runs. Use `--render-still` / `--render-sequence` to get
  images; never drive the GUI with synthetic input.
- Tests: `BlackHoleTests --gtest_filter=-Gpu*` (CPU only; every GPU suite starts with `Gpu`) and
  `--gtest_filter=GpuShaders*` (GPU harness; `BHR_TEST_GPU=<substring>` picks a device,
  skipped without an fp64 device).

## Rules that matter

- **Tests prove physics.** New shader physics gets a GPU harness test against an independent
  reference (closed form, CPU reference, or a convergence check). Tolerances come from the
  physics or the convergence order, never tuned until green.
- **GPU time limits.** Keep every test dispatch well under the ~2 s Windows TDR limit.
- **Long renders own the GPU.** While a long render runs: no GPU work, no Release build
  (its exe and `.spv` are in use). Build `--config RelWithDebInfo` and run CPU-only tests
  from `build/bin/RelWithDebInfo/` instead.
- **Renders are not bit-reproducible.** A few 64x8 trace units differ by about 1e-4
  relative between runs. Compare EXR channels against several baselines, not PNG diffs.
- **Shaders.** DXC `cs_6_6`, entry `main`, pure ASCII, no unused bindings (and no
  descriptor writes for them), no `out bool` next to `out`/`inout` structs, `inout` structs
  fully initialised. New entry points go in `BHR_SHADERS` (`cmake/CompileShaders.cmake`).
  Details: [Shader conventions](docs/Shader-Conventions.md), skill `add-shader`.
- **Headers compiled as both HLSL and C++.** `Shaders/Post/PostShared.hlsli` (with what it
  includes, such as `PostVhs.hlsli`) is the CPU `PostProcessCore` and the GPU post chain;
  `Shaders/FlatSpace/SkyModel.hlsli` is also `Source/Sky/SkyModel.h`. Code there must
  compile in both languages (see `Post/PostCompat.hlsli`); test the CPU side.
- **Portability.** CI builds with GCC on Ubuntu and MSVC on Windows. Avoid
  compiler-specific constexpr tricks; libm differs between platforms in the last bits, so
  tests must not depend on exact transcendental results.
- **File size limits.** Source and shader files at most 600 lines, test files at most 1000.
  `tools/check-file-size.sh` checks it (CI runs it first; `tools/install-hooks.sh` adds it
  to the pre-commit hook). Files that were already larger are listed in
  `tools/file-size-baseline.txt` and may only shrink: split, then run the check with
  `--update`. Never raise or add a baseline entry; split the file instead.
- **Include rules.** `tools/check-includes.sh` (CI and pre-commit): `App/Application.h` only
  from `Source/App/*.cpp`, `json.hpp` only in `.cpp` (headers use `json_fwd.hpp`), `imgui.h`
  only in `Source/UI`, `Source/App/Ui` and the labs. Its allowlist only shrinks.
- **Layers.** `tools/check-layers.sh` (CI and pre-commit): each `Source/` folder has a layer
  (table in the script, [Architecture](docs/Architecture.md#layers)); include only from your
  own or a lower layer, no Vulkan folder from a CPU one, no `using namespace` or anonymous
  namespace in headers. A new folder gets a row there. Its allowlist only shrinks.
- **C-style counts.** `tools/check-modern.sh` (CI and pre-commit) counts C casts, raw
  `new`/`delete`, the `sprintf` family, C arrays, `#define`, plain `enum`, `typedef` and Create/Destroy
  pairs; `tools/modern-baseline.txt` only goes down (`--update`). `.clang-tidy` is advisory.
- **Formatting.** Use fmt (`fmt::format`, `fmt::print`; `bhr::FormatTo` from
  `Source/Utils/Format.h` for fixed buffers), not the printf family or `std::format`. ImGui's
  own printf-style calls and the CUDA `.cu` files (nvcc cannot compile fmt) are the
  exceptions.
- **Modern C++.** Refactors and new code use modern C++20: `std::span`, `std::array`,
  `std::string_view`, `enum class`, `constexpr`, `std::optional` / `std::variant`, RAII and
  `std::unique_ptr` instead of Create/Destroy pairs, structured bindings. No C-style code
  where a modern form is better. Modernisation goes in its own commits, never mixed with
  pure moves. Hot per-frame paths stay allocation-free and free of virtual calls; headers
  shared with HLSL keep compiling as HLSL.
- **Docs follow code.** A user-visible change (flag, setting, env var, UI) updates the
  matching page in `docs/` in the same commit.

## Git and text

- Commit style: `feat(area): ...`, `fix(area): ...`, `refactor(area): ...`,
  `perf(area): ...`, `test: ...`, `docs: ...`; short lowercase summary; `;` joins two
  changes.
- Git LFS for binary assets (see `.gitattributes`). `docs/images/*.jpg` stay plain git so
  README images load on GitHub.
- No em-dash (U+2014) and no emoji in code, docs or commits; plain ASCII preferred. `tools/check-ascii.sh` (CI and pre-commit) fails on an em-dash or emoji under `Source/`, `Shaders/`,
  `Tests/`, `docs/` and `tools/`; there is no baseline.
- License: GPL v3.
