#pragma once

// PostProcessCore/LensBloom.h - host side of the lens-PSF bloom (BloomMode::Lens): the
// FFT grid size and the kernel spectrum (veiling-glare halo + diffraction PSF), shared by
// the CPU backend and the GPU chain (which uploads the spectrum and runs the per-frame
// FFTs on the GPU). The per-texel source is LensBloomSourceTexel in Post/PostShared.hlsli.

#include "PostProcessCore/PostSettings.h"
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
// mipH is part of the key: the kernel's texel scale (PSF, halo radius, reach) is in texels per frame
// height, so a new frame height with the same power-of-two grid (the VR governor, a resize) needs a
// new kernel.
uint64_t LensKernelHash(const PostProcessSettings& s, size_t nx, size_t ny, int mipH);

// The kernel spectrum per channel (nx*ny each, origin at 0,0), for a grid whose texels
// are 1/mipH frame heights. Rebuilds `model` when the diffraction PSF is needed and the
// model is stale. parallel = false keeps to the calling thread (a background build that must
// not take the pool from the frame loop); the result is the same bit for bit.
void BuildLensKernel(const PostProcessSettings& s, size_t nx, size_t ny, int mipH,
                     LensFlareModel& model, std::array<std::vector<Cplx>, 3>& out, bool parallel = true);

// Forward FFT (the sign and scale of Fft2D, -1) of a real nx*ny grid that is zero outside
// the rows -reach..reach (indices modulo ny). `rows` holds them: (2 reach + 1) x nx,
// starting at row -reach. Rows go through the transform in pairs and only half the columns
// are computed (the rest follows from the conjugate symmetry), so it costs about a quarter
// of a full complex transform. nx, ny powers of two, 2 reach + 1 <= ny.
void RealKernelFft(const std::vector<float>& rows, size_t nx, size_t ny, size_t reach,
                   std::vector<Cplx>& out, bool parallel);

} // namespace bhr::post
