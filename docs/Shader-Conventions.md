# Shader Conventions

Rules for the HLSL in `Shaders/`. The folder layout and which shader does what are on
[Architecture](Architecture.md#shaders-shaders); the build side (adding a shader,
rebuilding) on [Building](Building.md); the GPU test harness on [Testing](Testing.md).

## Compilation

- DXC compiles HLSL to SPIR-V. The default is `cs_6_6`. The suffixes
  `.vert.hlsl` and `.frag.hlsl` select `vs_6_6` and `ps_6_6`. Flags include
  `-spirv -fspv-target-env=vulkan1.3 -fvk-use-dx-layout`, include root `Shaders/`, entry
  point `main` (`cmake/CompileShaders.cmake`). Release builds use `-O3`; a single-config
  Debug build uses `-Zi -Od`.
- A new entry-point shader is one more line in `BHR_SHADERS` there. It compiles to
  `build/Shaders/<folder>/<name>.spv`, which the build copies to `<bin dir>/Shaders/`.
- DXC depfiles track the includes used by each entry point. There is no hot reload.
- Entry points are `.hlsl`; pure includes are `.hlsli` or `.hlsl` (both are used).
- Shader files are pure ASCII, comments included: a non-ASCII character in a comment has
  silently broken compilation.

## Bindings and push constants

- Vulkan bindings are declared with `[[vk::binding(binding, set)]]`. Storage images carry
  `[[vk::image_format("...")]]` matching the Vulkan format of the image (`rgba16f`,
  `r32ui`, `r32f`, ...), as in the tracers and the post chain.
- No descriptor layout is written by hand: the host reflects the compiled SPIR-V with
  SPIRV-Reflect (`Source/Renderer/SpirvReflect.*`, included as
  `<spirv-reflect/spirv_reflect.h>`) and builds set layouts and the push-constant range
  from it (`ComputePass`).
- DXC strips bindings a shader does not use, so they are missing from the reflected
  layout, and writing a descriptor for a missing binding crashes inside
  `vkUpdateDescriptorSets` (a segfault, not a validation error). Either declare only the
  bindings the shader uses, or do what the post chain does: declare one shared binding
  table (`Post/PostGpu.hlsli`) and have the host write only the bindings the reflected
  layout still contains. A shader that must keep a binding live writes to it
  (`AnalyticShadow` writes the straight ray direction to `g_EscapeDir` so its layout
  matches `TileTransport`'s).
- Declare a push-constant struct in the entry-point file itself and mirror it by hand in
  C++. Sharing the struct through an include has miscompiled in DXC.
- A struct read from a `StructuredBuffer` and mirrored in C++ (the post chain's
  `PostFrameGpu`, `FlareEmitter`, `FlareGhost`) gets the tight DX layout from
  `-fvk-use-dx-layout`, but Vulkan's storage-buffer rules still apply: every `float2` at an
  offset that is a multiple of 8, no `float3` crossing a 16-byte boundary, and the array
  stride (the struct size) a multiple of the struct's alignment (8 with a `float2`, 16 with
  a `float3`). Order the members (vectors first) and pad by hand, and `static_assert` the
  size and offsets in C++. A violation compiles and runs, but the validation layer reports
  `VUID-VkShaderModuleCreateInfo-pCode-08737`; `spirv-val --target-env vulkan1.3 x.spv`
  finds it without a device.

## Coordinates and precision

- Right-handed, Z up. The black hole's spin is along +Z; coordinates are ingoing Cartesian
  Kerr-Schild, 4-vectors stored as `double4` with component 0 = `t` (see
  [Physics](Physics.md)).
- The geodesic core (`KerrSchildKS`, `GeodesicKS`, `TetradKS`, `CaptureKS`, `Disk`,
  `DiskVolume`) is written in `double`. The full tile render runs it in fp64. The
  progressive preview and VR use an fp32 build of the same source: a wrapper
  (`Progressive/SparseTransportF32.hlsl`; likewise `Tests/ShaderTestsF32.hlsl` and
  `Progressive/GenerateSamples.hlsl`) does `#define KS_FP32 1`, `#define double float`,
  `#define double3 float3`, `#define double4 float4` and then includes the fp64 code.
  `KS_FP32` switches the few precision-specific spots (`SqrtKS`, the divide guard
  `KS_TINY`, the Hamiltonian-drift tolerance `KS_H_TOL`, the gas sample counts). Write
  the core so it compiles both ways: no literal that underflows in float (use `KS_TINY`),
  no `double`-only overloads.
- Double arithmetic on the GPU is limited to `+ - * /` and `sqrt`, and DXC lowers
  `sqrt(double)` through float. Use `SqrtKS` / `LengthKS` for double square roots, and
  cast to float explicitly for anything else (for example `atan2` of the swept angle).
- Colour, sky and post-processing code is float.

## Code shared with C++

Some includes are compiled by both DXC and the C++ compiler, so the two sides cannot
drift apart:

- `FlatSpace/SkyModel.hlsli` (host: `Source/Sky/SkyModel.h`). Its header lists the rules:
  `f` suffix on every float literal, no swizzles, no `out` parameters, no
  `asuint` / `asfloat`, functions marked `SKY_FN`, only intrinsics that exist in both
  HLSL and glm.
- `Post/PostShared.hlsli` (host: `Source/PostProcessCore/PostKernels.h`; the settings and the uploaded structs alone: `PostSettings.h`, `PostFrameBuilders.h`), written
  against the common subset in `Post/PostCompat.hlsli`. It only includes the parts, one
  header per effect (`PostTonemap`, `PostBloom`, `PostFlare`, `PostStress`,
  `PostComposite`, `PostCamera`, `PostGrain`, `PostFftSources`, `PostVhs`), over
  `PostConstants`, `PostCommon` and `PostFrameTypes` (the uploaded per-frame structs). A
  GPU entry shader includes `Post/PostGpu.hlsli` (types and bindings) and only the effect
  headers it runs, so an effect edit rebuilds only its shaders. A new part includes what
  it uses and is added to `PostShared.hlsli`.
- `Post/PostDither.hlsli` (host: `Source/PostProcessCore/OutputDither.h`), the output
  dither of `Composite/PreviewDisplay.hlsl` and of the 8-bit PNG writer, on the same subset.
- `BlackHole/Codes.hlsli` and `Tests/TestCodes.hlsli`: plain `#define`s only.

`BlackHole/BlackHoleCommon.hlsl` (`GpuBlackHole`) is not shared but mirrored: it must match
`Source/BlackHole/BlackHoleParams.h`, which asserts the 304-byte size.

## Thread groups

`[numthreads(8, 8, 1)]` for most screen-space passes, but not all. One thread per sample,
star, test case or particle uses `(64, 1, 1)`: `SparseTransport`, `StarGen`, the GPU test
kernels, the ParticleLab splat and the volume clear, deposit and resolve passes, and the
post chain's `PostSmear` and `PostVhs`. `PostFft` and `PostFftMul` use `(256, 1, 1)`;
`PostLensLoad` and the ParticleLab clear and tonemap passes use `(16, 16, 1)`;
`FixupIndirect` is a single `(1, 1, 1)` thread. The host's dispatch size must match:
check the shader before assuming a group size.

## Performance

- HLSL evaluates both arms of `cond ? a : b`. Use a real `if` when an arm is expensive
  (the procedural sky lookup in `SkyLookup.hlsl` is the example).
- Keep one GPU submission well under the ~2 s Windows watchdog (TDR) limit; the full
  render's unit scheduler and the GPU tests are sized for this.

## Compiler pitfalls

These cost real debugging time; follow them in every shader.

- Never combine an `out bool` parameter with `out` / `inout` struct parameters in one
  function. The compiler has silently zeroed the struct on copy-back. Return a value (for
  example a `float` flag) and pass the structs `inout`.
- Prefer `inout` over `out` for structs, and initialise every field of an `inout` struct
  before the call, even fields the callee does not read.
- Do not pass many same-typed arguments in a row: group them in a struct (the integrator
  takes a `KSScene` for this reason), so a swapped pair cannot compile silently.
