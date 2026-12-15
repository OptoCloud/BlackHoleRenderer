# Contributing

Using a coding agent? [AGENTS.md](AGENTS.md) is the short guide for it (layout, build, test, rules), and `.claude/skills/` has task recipes (build, tests, headless renders, adding a shader).

## Build and test loop

```
cmake --preset default                              # once; needs VCPKG_ROOT and the Vulkan SDK
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

- Build details, the Windows CMake pitfall and Linux packages: [Building](docs/Building.md). With MSBuild pass `--parallel`, not raw `/m` flags.
- Run the app and the tests from the bin directory (`build/bin/<Config>/` or `build/bin/`): shaders load from `Shaders/` relative to the working directory.
- There is no shader hot reload: rebuild and restart after any HLSL change.
- A running exe locks its own link step. During a long Release render, build another configuration ([Building](docs/Building.md#building-while-a-render-is-running)) and do not run GPU tests.
- Check GUI changes with tests, logs and headless jobs (`--render-still`, `--render-sequence`, `BHR_SHOT`), not by driving the desktop with synthetic input. Pass `--no-startup` (or `BHR_NOSTARTUP=1`) to scripted runs so the app does not stop on the main menu.
- Final renders are not bit-reproducible: compare EXR channels against several baselines, not PNGs ([Headless rendering](docs/Headless-Rendering.md#comparing-renders)).

CI (`.github/workflows/build.yml`) builds Release on `windows-latest` and `ubuntu-24.04`, runs `ctest` and builds the release package; a pushed `vX.Y.Z` tag publishes a release ([Building](docs/Building.md#packages-and-releases)). Its runners have no fp64 GPU, so the GPU suites skip there: run them locally when you touch shaders or the GPU post chain.

## Tests

All suites live in one GoogleTest executable, `BlackHoleTests`. [Testing](docs/Testing.md) has the suite list, the GPU shader harness and how to add a test. The rules that matter in review:

- Tolerances must follow from physics or from the convergence order of the method, not be tuned until the test passes.
- GPU tests check the shipped HLSL against references written independently in the test, and keep every dispatch well under the Windows GPU watchdog (about 2 s).
- New CPU logic that should be testable goes in code without GPU or GUI dependencies.

## Shader rules

Read [Shader conventions](docs/Shader-Conventions.md) before changing HLSL. In short: pure ASCII, no unused bindings (descriptor layouts are reflected from the SPIR-V, and writing a descriptor for a stripped binding crashes), no `out bool` next to `out` / `inout` structs, every `inout` struct fully initialised, and shared Kerr-Schild core code must compile and behave in both fp64 and fp32. New entry-point shaders go in `BHR_SHADERS` in `cmake/CompileShaders.cmake`.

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
