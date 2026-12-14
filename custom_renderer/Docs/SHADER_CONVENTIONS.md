# Shader Conventions

- All shaders are HLSL, compiled to SPIR-V via DXC (cs_6_6 profile, `cmake/CompileShaders.cmake`)
- Coordinate system: Z-up, right-handed; the black-hole spin is along +Z (ingoing Cartesian Kerr-Schild)
- Vulkan bindings via `[[vk::binding(binding, set)]]`; descriptor layouts are reflected from the SPIR-V
- Thread group size: `[numthreads(8, 8, 1)]` for most screen-space passes, but not all:
  `SparseTransport`, `StarGen`, the GPU test kernels and the ParticleLab splat/volume passes use
  `(64, 1, 1)` (one thread per sample, star, test case or particle), the ParticleLab clear and
  tonemap passes use `(16, 16, 1)`, and `FixupIndirect` is a single `(1, 1, 1)` thread. Check the shader before assuming a group size.
- Entry point: `main` for all compute shaders
- Double precision (`double`) is used for the geodesic core (KerrSchildKS / GeodesicKS /
  TetradKS / CaptureKS / Disk). The full tile render runs it in fp64. The progressive preview
  and VR use an fp32 build of the same source: a wrapper (`Progressive/SparseTransportF32.hlsl`,
  likewise `Tests/ShaderTestsF32.hlsl`) does `#define KS_FP32 1`, `#define double float`,
  `#define double3 float3`, `#define double4 float4` and then includes the fp64 shader.
  `KS_FP32` switches the few precision-specific spots (SqrtKS, denormal guards, the
  Hamiltonian-drift tolerance `KS_H_TOL`). Write the core so it compiles both ways.
- Shader files must be pure ASCII.
