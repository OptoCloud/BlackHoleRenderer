# Contributing

This guide covers the renderer in `custom_renderer/`.

## Build and test loop

```
cd custom_renderer
cmake --preset default                              # once; needs VCPKG_ROOT and the Vulkan SDK
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

- On Windows use the CMake bundled with Visual Studio 2026 (or any CMake that knows the "Visual Studio 18 2026" generator). With MSBuild pass `--parallel`, not raw `/m` flags.
- Every shader depends on every `.hlsl` / `.hlsli` file, so an include edit rebuilds all shaders. There is no hot reload: rebuild after any HLSL change. New entry-point shaders are added to `BHR_SHADERS` in `cmake/CompileShaders.cmake` (entry point `main`, profile `cs_6_6`, `-fspv-target-env=vulkan1.3`).
- Run the app and the tests from the bin directory (`build/bin/<Config>/` or `build/bin/`): shaders load from `Shaders/` relative to the working directory.
- A running exe locks its own link step. If a long Release render is running, build `--config RelWithDebInfo` instead: it lands in `bin/RelWithDebInfo/` and leaves the running exe and its `.spv` files alone.
- Check GUI changes with tests, logs and headless jobs (`--render-still`, `--render-sequence`, `BHR_SHOT`), not by driving the desktop with synthetic input. Pass `--no-startup` (or `BHR_NOSTARTUP=1`) to scripted runs so the app does not stop on the main menu.
- Final renders are not bit-reproducible run to run (a few whole trace units differ by about 1e-4 relative). An 8-bit PNG diff hides this: compare EXR channels against several baseline runs.

CI (`.github/workflows/build.yml`) builds Release on `windows-latest` and `ubuntu-24.04` and runs `ctest`. It installs no CUDA, so ParticleLab's CUDA backend is not built there.

## Tests

All suites live in one GoogleTest executable, `BlackHoleTests` (`custom_renderer/Tests/`). Add a new test file to the `add_executable(BlackHoleTests ...)` list in `Tests/CMakeLists.txt`.

```
BlackHoleTests --gtest_filter=-GpuShaders*      # CPU only
BlackHoleTests --gtest_filter=GpuShaders*       # GPU harness only
```

### GPU harness

`Shaders/Tests/ShaderTests.hlsl` (fp64) and `ShaderTestsF32.hlsl` (fp32) hold test kernels selected by a push constant. `Tests/TestGpuShaders.cpp` dispatches them headless on Vulkan and compares the results with references computed independently in the test. The kernels include the shipped shader code (Kerr-Schild metric, geodesic integrator, tetrad, disk, capture shortcut), so the harness tests what ships, not a copy.

- The GPU suites skip themselves without an fp64-capable Vulkan device. `BHR_TEST_GPU=<name substring>` picks the device.
- **TDR rule**: keep every test dispatch well under the Windows GPU watchdog (about 2 s). A single 1e5 M weak-field ray lost the device; 2e4 M is fine. After a device loss, `vkAllocateDescriptorSets` errors in later tests are only fallout: fix the first failure.
- Do not run GPU tests while a long render is using the GPU.
- Tolerances must be justified by physics or by the convergence order of the method, not tuned until the test passes.

## Shader rules

- **Pure ASCII.** Every `.hlsl` / `.hlsli` file, comments included. Write `alpha`, `<=`, `^2` instead of symbols.
- **Never use `out bool` together with `out` / `inout` struct parameters.** The compiler can silently zero the struct on copy-back. Return a value instead and pass structs `inout`.
- **Prefer `inout` with explicit initialisation over `out` structs, and initialise every field** of an `inout` struct, including fields the callee does not use.
- **No unused bindings.** Descriptor set layouts are built by SPIRV-Reflect from the compiled `.spv` (`Source/Renderer/SpirvReflect.*`). DXC strips bindings the shader never uses, so a declared-but-unused binding is missing from the layout, and writing a descriptor for it crashes in `vkUpdateDescriptorSets` (a segfault, not a validation error). Remove unused bindings and never write descriptors for bindings the shader does not use. Include the reflect header as `<spirv-reflect/spirv_reflect.h>`.
- Bindings are declared with `[[vk::binding(binding, set)]]`; storage images also carry `[[vk::image_format(...)]]`.
- Screen-space passes mostly use `[numthreads(8, 8, 1)]`.
- **Precision.** The full render (`TileTransport.hlsl`) traces in `double`. `Progressive/SparseTransportF32.hlsl` compiles the same Kerr-Schild core with `#define double float` for the preview and VR, and `KS_FP32` guards the few precision-specific spots. Shared core code must compile and behave in both precisions; the `GpuShadersF32` suite covers the fp32 build.
- Coordinates are ingoing Cartesian Kerr-Schild, spin along +Z, Z up.

## Code style

There is no `.clang-format` or `.editorconfig`; follow the surrounding code.

- C++20. Headers start with `#pragma once`, then a one-line comment naming the file and its purpose (for example `// App/KeyBindings.h - the rebindable keys: ...`).
- Everything lives in `namespace bhr` (closed with `} // namespace bhr`); file-local helpers go in an anonymous namespace.
- Types and functions in PascalCase (`TileRenderer`, `StartHeadlessJob()`), locals and parameters in camelCase.
- Members `m_name`, statics `s_name`, constants `kName` (`static constexpr` or `constexpr` in an anonymous namespace).
- 4-space indent, no tabs. Allman braces (opening brace on its own line) for functions, classes, structs and most blocks; `namespace bhr {` keeps its brace on the line. Some files (for example `Timeline.cpp`) put block braces on the same line inside functions: keep the style of the file you are editing.
- Logging through `Utils/Log.h`: `LOG_TRACE`, `LOG_DEBUG`, `LOG_INFO`, `LOG_WARN`, `LOG_ERROR`, `LOG_FATAL` (spdlog, `{}` formatting).
- Environment switches go through `Utils/Env.h` (`EnvFlag`, `EnvNumber`, `EnvNumbers`, `EnvString`) and are named `BHR_*`. A flag is on unless it is empty, `0`, `false` or `off`. Document new ones in [Environment Variables](docs/Environment-Variables.md).
- Comments explain why, including the physics and the failure that a guard prevents.

## Text

- **No em-dash characters** in code, comments, docs or commit messages. Use commas, colons or parentheses. Plain ASCII hyphens only.
- No emoji.

## Commits

- Conventional prefixes with an area: `feat(area):`, `fix(area):`, `refactor(area):`, `perf(area):`, plus `test:` and `docs:`. Areas in use include `far`, `gpu`, `post`, `app`, `renderer`, `physics`, `sky`, `shaders`, `geodesic`, `preview`.
- A short lowercase summary of what changed; join two changes with `;`. Say so when output is unchanged, for example `perf(geodesic): reuse the first RK4 stage the loop already computed (output identical)`.
- Do not commit build output or local files such as `calibration.json`, renders, screenshots or the `user/` settings folder.

## License

By contributing you agree that your contribution is licensed under the GNU General Public License v3.0 (see [LICENSE](LICENSE)).
