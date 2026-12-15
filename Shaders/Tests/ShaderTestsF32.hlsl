// Tests/ShaderTestsF32.hlsl - the GPU test kernels compiled in SINGLE precision.
//
// Same source as ShaderTests.hlsl with every `double` of the Kerr-Schild core turned into
// `float`, exactly as Progressive/SparseTransportF32.hlsl does for the preview and VR
// tracer. Without this nothing checked that build: an fp32-only regression (KS_TINY,
// KS_H_TOL, a guard that only exists under KS_FP32) was caught by eye in the headset.

#define KS_FP32 1
#define double  float
#define double3 float3
#define double4 float4

#include "ShaderTests.hlsl"
