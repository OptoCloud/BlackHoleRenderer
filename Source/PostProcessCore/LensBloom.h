#pragma once

// PostProcessCore/LensBloom.h - host side of the lens-PSF bloom (BloomMode::Lens): the
// FFT grid size and the kernel spectrum (veiling-glare halo + diffraction PSF), shared by
// the CPU backend and the GPU chain (which uploads the spectrum and runs the per-frame
// FFTs on the GPU). The per-texel source is LensBloomSourceTexel in Post/PostShared.hlsli.

#include "PostProcessCore/PostProcessCore.h"
#include "PostProcessCore/Fft.h"
#include "PostProcessCore/LensFlareModel.h"

#include <array>
#include <cstdint>
#include <vector>

namespace bhr::post {

// Grid for a mw x mh half-res bloom level: N >= size + kernel reach on each axis (the
// circular convolution stays linear), powers of two.
struct LensBloomGrid { size_t nx = 0, ny = 0; };
LensBloomGrid LensBloomGridSize(const PostProcessSettings& s, int mw, int mh);

// Hash of everything the kernel spectrum depends on (settings and grid size).
uint64_t LensKernelHash(const PostProcessSettings& s, size_t nx, size_t ny);

// The kernel spectrum per channel (nx*ny each, origin at 0,0), for a grid whose texels
// are 1/mipH frame heights. Rebuilds `model` when the diffraction PSF is needed and the
// model is stale.
void BuildLensKernel(const PostProcessSettings& s, size_t nx, size_t ny, int mipH,
                     LensFlareModel& model, std::array<std::vector<Cplx>, 3>& out);

} // namespace bhr::post
