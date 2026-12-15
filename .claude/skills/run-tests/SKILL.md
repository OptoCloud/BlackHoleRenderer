---
name: run-tests
description: Run the renderer's GTest suite (BlackHoleTests), CPU-only or the GPU shader harness, directly or through ctest, and write new GPU shader tests safely. Use after code or shader changes, when asked to run or add tests, or to verify a fix without launching the GUI.
---

# Run tests

`BlackHoleTests` is a single GTest executable (built by the `build-renderer` skill), also
registered with ctest. The GPU tests read the compiled `.spv` from the build tree, so the
binary can run from its bin dir.

## Before running

- Never run GPU tests while a long render runs (device contention, TDR can take the render
  down). During a Release render, build `--config RelWithDebInfo` and run CPU-only tests from
  `build/bin/RelWithDebInfo/`.

## Commands

From `<repo>/build/bin/<Config>/`:

```
BlackHoleTests --gtest_filter=-Gpu*             # CPU only (excludes GpuShaders*, GpuPost)
BlackHoleTests --gtest_filter=GpuShaders*       # GPU harness only
BlackHoleTests --gtest_filter=Timeline.*        # one suite
BlackHoleTests                                  # everything
```

ctest from `<repo>`: `ctest --test-dir build -C Release` (add
`-E Gpu` for CPU only, `-R <regex>` to select).

`BHR_TEST_GPU=<device name substring>` picks the GPU. GPU tests skip when there is no
fp64-capable Vulkan device. `ShaderReflection` is CPU only (it reflects `.spv` files).

## GPU harness

- `Shaders/Tests/ShaderTests.hlsl` (fp64) and `ShaderTestsF32.hlsl` (fp32) hold test kernels
  selected by push constant; they include the shipped HLSL. `Tests/TestGpuShaders.cpp`
  dispatches them and compares against references written independently in the test.
- New shader physics: add a test kernel and check it against an independent formula.
  Tolerances must be justified by physics or convergence order, never tuned to pass.
- Keep every dispatch well under the ~2 s Windows TDR limit (a 1e5 M weak-field ray lost the
  device; 2e4 M is fine). `vkAllocateDescriptorSets` errors after a device loss are fallout.

## Other checks

`Tests/shadow_check.py [path/to/BlackHoleRenderer]` renders headless stills and checks the
shadow size against closed-form results (needs a GPU, python OpenEXR and numpy; exit 0 =
pass). Same GPU rules apply.
