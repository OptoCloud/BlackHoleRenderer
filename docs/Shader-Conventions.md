# Shader Conventions

Rules for the HLSL in `Shaders/`. The build side (adding a shader, rebuilding) is on
[Building](Building.md); the GPU test harness on [Testing](Testing.md).

## Compilation

- All shaders are HLSL compute shaders, compiled to SPIR-V by DXC: profile `cs_6_6`,
  `-fspv-target-env=vulkan1.3`, `-fvk-use-dx-layout`, entry point `main`
  (`cmake/CompileShaders.cmake`). A new entry-point shader is added to `BHR_SHADERS` there.
- Every shader depends on every `.hlsl` / `.hlsli`, so an include edit rebuilds all
  shaders. There is no hot reload.
- Shader files are pure ASCII.

## Bindings

- Vulkan bindings are declared with `[[vk::binding(binding, set)]]`. Descriptor layouts are
  reflected from the compiled SPIR-V (SPIRV-Reflect).
- DXC strips bindings a shader does not use, and writing a descriptor for a stripped binding
  crashes inside `vkUpdateDescriptorSets`. Do not leave unused bindings declared, and do not
  write descriptors for them.

## Coordinates and precision

- Right-handed, Z up. The black hole's spin is along +Z; coordinates are ingoing Cartesian
  Kerr-Schild (see [Physics](Physics.md)).
- The geodesic core (KerrSchildKS / GeodesicKS / TetradKS / CaptureKS / Disk) is written in
  `double`. The full tile render runs it in fp64. The progressive preview and VR use an fp32
  build of the same source: a wrapper (`Progressive/SparseTransportF32.hlsl`, likewise
  `Tests/ShaderTestsF32.hlsl`) does `#define KS_FP32 1`, `#define double float`,
  `#define double3 float3`, `#define double4 float4` and then includes the fp64 shader.
  `KS_FP32` switches the few precision-specific spots (SqrtKS, denormal guards, the
  Hamiltonian-drift tolerance `KS_H_TOL`). Write the core so it compiles both ways.

## Thread groups

`[numthreads(8, 8, 1)]` for most screen-space passes, but not all: `SparseTransport`,
`StarGen`, the GPU test kernels and the ParticleLab splat and volume passes use `(64, 1, 1)`
(one thread per sample, star, test case or particle), the ParticleLab clear and tonemap
passes use `(16, 16, 1)`, and `FixupIndirect` is a single `(1, 1, 1)` thread. Check the
shader before assuming a group size.

## Compiler pitfalls

These cost real debugging time; follow them in every shader.

- Never combine an `out bool` parameter with `out` / `inout` struct parameters in one
  function. The compiler has silently zeroed the struct on copy-back. Return a value (for
  example a `float` flag) and pass the structs `inout`.
- Prefer `inout` over `out` for structs, and initialise every field of an `inout` struct
  before the call, even fields the callee does not read.
- Keep comments ASCII: a non-ASCII character in a comment has silently broken compilation.
