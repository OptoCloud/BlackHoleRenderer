#pragma once

// PostProcessCore/LensFlareModel.h — host-side precompute for the physically-based
// lens flare. Everything here depends ONLY on the aperture/lens settings (not the
// frame), so it is built once and reused until those settings change. The result
// (an RGB diffraction PSF + a ghost table) is uploaded by each backend and then
// consumed per-pixel by the shared functions of PostKernels.h (Post/PostFlare.hlsli).
//
// Two precomputes, matching the two physical mechanisms:
//   * PSF   — Fraunhofer diffraction of the aperture: |FFT(aperture)|^2, sampled
//             across several wavelengths and composited to RGB (Kakimoto 2004).
//   * Ghosts— paraxial ray-transfer (ABCD) of every reflective interface pair of
//             a built-in parametric lens, giving each ghost an axial placement,
//             a size, a two-bounce Fresnel intensity, and an AR-coating tint
//             (Hullin 2011 / Lee & Eisemann 2013).
//
// Host-only (uses <vector>, FFT, std::complex). NOT compiled into device code.

#include "PostProcessCore/PostSettings.h"

#include <cstdint>
#include <vector>

namespace bhr::post {

struct LensFlareModel
{
    int                     psfDim = kFlarePsfDim; // square RGB PSF side
    std::vector<Half4>      psf;                    // psfDim*psfDim, peak-normalized
    std::vector<FlareGhost> ghosts;                 // <= kMaxFlareGhosts entries
    uint64_t                hash  = 0;              // settings hash that produced it
    bool                    valid = false;
};

// Hash of just the aperture/lens settings that affect the model, so a backend can
// cheaply detect when a rebuild is needed.
uint64_t LensFlareModelHash(const PostProcessSettings& s);

// Build the diffraction PSF and the ghost table from the aperture/lens settings.
void BuildLensFlareModel(const PostProcessSettings& s, LensFlareModel& out);

// Build the per-frame emitter list driving the flare: the explicit point lights
// in `s` (the default and normally the only source), plus, ONLY when
// s.autoSourcesEnable is set, genuinely unresolved point sources found in the
// HDR (strict local maxima above s.sourceThreshold, post-exposure, whose energy
// is concentrated within ~2 px; extended or elongated features are rejected).
// Colors are exposure-applied so the flare tracks exposure like bloom. Writes up
// to `maxOut` emitters and returns the count. Host-only; both backends call it
// on their host-accessible input buffer.
int ExtractFlareEmitters(const Half4* hdr, int w, int h, const PostProcessSettings& s,
                         FlareEmitter* out, int maxOut);

} // namespace bhr::post
