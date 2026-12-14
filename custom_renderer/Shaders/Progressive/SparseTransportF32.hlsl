// Progressive/SparseTransportF32.hlsl - the sparse preview tracer in SINGLE precision.
//
// Same source as SparseTransport.hlsl, compiled with every `double` in the
// Kerr-Schild core (KerrSchildKS / GeodesicKS / TetradKS / CaptureKS / Disk)
// turned into `float`. GPUs run float64 many times slower than float32, and the
// integrator is the whole cost of a traced ray, so this is the variant that can
// hold a headset frame rate (used by the VR per-eye renderers).
//
// What it gives up: accuracy where the double path needs its extra digits, i.e.
// rays that orbit close to the photon ring or graze the horizon. The Hamiltonian
// drift tolerance is loosened to what float can resolve (see KS_H_TOL). It is a
// preview: the full-quality tile render stays double.
//
// KS_FP32 switches the few places that are precision-specific (SqrtKS, the
// denormal guards, the step-acceptance tolerance).

#define KS_FP32 1
#define double  float
#define double3 float3
#define double4 float4

#include "SparseTransport.hlsl"
