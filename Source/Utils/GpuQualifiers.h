#pragma once

// Utils/GpuQualifiers.h - host/device qualifier macros so Source/Physics compiles
// unmodified as plain C++ (CPU reference, Tests/) and as CUDA device code (ParticleLab's
// CUDA backend, ParticleBackend/CudaParticleBackend.cu, includes Physics/Particle.h).

// Outside a CUDA translation unit these expand to nothing: ordinary host
// compilers never see __host__/__device__/__global__.

#if defined(__CUDACC__)
    #define BHR_HD     __host__ __device__
    #define BHR_DEVICE __device__
    #define BHR_GLOBAL __global__
#else
    #define BHR_HD
    #define BHR_DEVICE
    #define BHR_GLOBAL
#endif
