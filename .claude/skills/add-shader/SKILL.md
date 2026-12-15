---
name: add-shader
description: Add or change an HLSL compute shader end to end (HLSL file, BHR_SHADERS entry, ComputePass in C++, push-constant struct, descriptors, tests). Use when creating a new compute pass, splitting a shader, changing a shader's bindings or push constants, or when a shader fails to compile or crashes in vkUpdateDescriptorSets.
---

# Add a compute shader

Rules: [Shader conventions](../../../docs/Shader-Conventions.md). Read it first.

## 1. HLSL

- File under the matching `Shaders/<Area>/` folder, PascalCase name (`Shaders/Post/PostLink.hlsl`).
  Pick an existing shader of the same kind as a template.
  Shared code goes in a `.hlsl`/`.hlsli` include beside it.
- Entry point `main`, `[numthreads(...)]` per the conventions (8x8x1 for screen passes,
  64x1x1 for one thread per item). Guard the tail: `if (id.x >= width || id.y >= height) return;`.
- Bindings: `[[vk::binding(b, set)]]`. Push constants: one `[[vk::push_constant]]` struct.
- Pure ASCII, including comments.
- Geodesic code is written in `double` and must also compile as fp32 through the
  `KS_FP32` wrappers (`Progressive/SparseTransportF32.hlsl`, `Tests/ShaderTestsF32.hlsl`).
- Never `out bool` next to `out`/`inout` struct parameters; initialise every field of an
  `inout` struct before the call.

## 2. Build registration

Add the path (relative to `Shaders/`) to `BHR_SHADERS` in `cmake/CompileShaders.cmake`.
Includes need no registration: every shader depends on every `.hlsl`/`.hlsli`. The `.spv`
lands in `build/Shaders/<Area>/Name.spv` and is copied to `<bin dir>/Shaders/`.

Quick compile check without a full build:

```
dxc -spirv -T cs_6_6 -E main -fspv-target-env=vulkan1.3 -fvk-use-dx-layout -O3 \
    -I Shaders Shaders/<Area>/Name.hlsl -Fo /tmp/Name.spv
```

## 3. C++ side

- `bhr::ComputePass` (`Source/Renderer/ComputePass.h`):
  `m_pass.Create(device, &cache, "Shaders/<Area>/Name.spv", keepSets)`; `Bind`, `Push`,
  `Destroy`. Set layouts and the push range are reflected from the SPIR-V.
- Mirror the push block as a C++ struct with the same layout (`-fvk-use-dx-layout`: HLSL
  packing, 16-byte rows for vectors that would straddle). `Push` logs once if the C++
  struct is larger than the shader's block.
- Write descriptors ONLY for bindings the shader actually uses. DXC strips unused ones, they
  are absent from the reflected layout, and writing them faults inside
  `vkUpdateDescriptorSets`.
- Dispatch `ceil(width/8), ceil(height/8), 1` (or per group size) and add the barriers the
  next pass needs.

## 4. Tests

- Shader physics or math: add a `TEST_*` code in `Shaders/Tests/TestCodes.hlsli`, a case in
  `Shaders/Tests/ShaderTests.hlsl`, and a `GpuShaders.*` test in `Tests/TestGpuShaders.cpp`
  that checks it against an independent reference (skill `run-tests`). Keep dispatches far
  under the ~2 s Windows TDR limit.
- Bindings and push sizes C++ relies on: `Tests/TestShaderReflection.cpp` checks the
  reflected layout of the sky shaders (CPU only, reads the `.spv`); add a case there when a
  C++ struct must match a shader block.
- Post shaders that have a CPU twin (`Source/PostProcessCore`): keep both paths in step and
  test the CPU path in `Tests/TestPostProcess.cpp` or the dedicated suite.

## 5. Docs

New pass in the frame: update `docs/Architecture.md`. New physics: `docs/Physics.md`.
