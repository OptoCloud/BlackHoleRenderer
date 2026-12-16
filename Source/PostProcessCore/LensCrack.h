#pragma once

// PostProcessCore/LensCrack.h - cracked glass in the camera (camera glitch style).
// Host-only (flood fill, FFT kernels).
//
// Where the glass is decides what a crack looks like (PostProcessSettings::crackSite):
//   LensElement (default): a thick curved element near the aperture stop, held at its rim
//     in a cell. It fractures from the rim (edge flaws, cell contact): cracks run across as
//     chords, fork, and turn to meet the free rim at right angles. Being at the stop, the
//     crack is never imaged: every pixel sees nearly the whole element (footprint ~ the
//     stop, drifting only slightly with field angle), so each fragment acts as a decentred
//     piece of the lens (a weak prism) and forms its own displaced copy of the WHOLE frame,
//     weighted by its share of the stop: double / triple vision that shifts gently across
//     the frame. The crack faces run through the element's thickness; light meeting them
//     is reflected (TIR) and diffracted into flare streaks and a broad haze.
//   CoverGlass: the flat glass over the sensor, a fraction of a millimetre in front of
//     focus. The footprint is small (rho ~ 1% of the frame), so the crack shows as a soft
//     line where the image steps between fragments; flat glass cracks as long wandering
//     cracks across the plate.
// Both are one model: a pixel's footprint on the cracked glass is a disk of radius rho
// centred at C + kappa (p - C) (kappa = 1 at the sensor, small near the stop).
//
// Permanence: the cracks open at fixed thresholds of the running tidal peak, each along
// the tidal axis of the frame it formed in (fractureAxis), and once formed nothing about
// them changes: the face width and the fragment shifts do not follow the current stress.
// A later crack only splits existing fragments: of the pieces one fragment breaks into,
// the largest keeps its shift and the others get the parent's shift plus their own.
//
// Root cause, not look: tidal tension past the glass's fracture strength drives a crack
// across the front element. Glass cracks run at ~1.5 km/s, so a crack appears whole in
// one frame; it runs perpendicular to the tension, wanders and kinks at flaws, branches,
// and stops where it meets an earlier crack (T junction) or the rim. Once open it never
// closes (it follows the running tidal peak).
//
// A sensor pixel collects the light that crossed its footprint on the glass; everything
// follows from what lies inside that disk:
//   - fragments: pieces cut off by the cracks settle with slightly different tilts, so
//     each forms its own, slightly shifted image. A pixel sees the area-weighted mix of
//     the fragments in its footprint: away from a crack one image, across it a soft band
//     where the image doubles and steps. The band IS the visible crack, blurred by rho.
//   - the crack faces: the light that hits them (crack length in the footprint times an
//     effective width, which opens with the current stress) leaves the direct image, so
//     the crack reads as a soft dark line on bright areas. The faces are tilted glass/air
//     interfaces: much of that light is reflected (total internal reflection) a short
//     way sideways, a glow along the crack. The rest is diffracted by the thin crack and its hackle chips (a slit of width e spreads
//     light into a sinc^2 streak PERPENDICULAR to the crack, reach ~ lambda / e, so a mix
//     of widths gives a bright core and long coloured tails) and scattered by the rough
//     fracture surface (a short haze). Done on a half-res grid by FFT, one
//     kernel per crack-orientation bin.

#include <array>
#include <cstdint>
#include <vector>

#include "PostProcessCore/Fft.h"
#include "PostProcessCore/PostFrameBuilders.h"

namespace bhr::post {

inline constexpr int   kCrackBins    = 8;       // crack-orientation bins for the streak kernels
inline constexpr int   kCrackCount   = 4;       // primary fractures
// Running tidal peak at which crack k forms (fixed, so a grading script can tell exactly
// when each crack opens and record the tidal axis of that frame in fractureAxis[k]).
inline constexpr float kCrackThreshold[kCrackCount] = {0.90f, 0.96f, 1.08f, 1.20f};
inline constexpr float kCrackBlur    = 0.012f;  // cover glass: footprint radius rho, frame heights
inline constexpr float kCrackWidth   = 0.0080f; // cover glass: effective width of the crack faces
                                                // (gap + chipped edges), frame heights

// Geometry of the cracked glass in image-pixel units (the glass is a disk of radius Re
// about C; a pixel p sees the disk (C + kappa (p - C), rho)).
struct CrackGeom
{
    Vec2  C = Vec2(0.0f);
    float Re = 1.0f, rho = 1.0f, kappa = 1.0f;
    float width = 0.0f;     // effective crack-face width (light on the faces = length x width)
    float glow  = 1.0f;     // reach of the reflected glow, px
    float shiftA = 4.0f, shiftB = 6.0f;   // fragment image shift (A + B u) px at 720p, x crackShear
    bool  lens = true;      // LensElement: cracks start at the rim and meet it at right angles
};
CrackGeom LensCrackGeometry(const PostProcessSettings& s, int w, int h);

struct CrackSeg
{
    Vec2 a = Vec2(0.0f), b = Vec2(0.0f);
};

// The crack network projected to image pixels (it extends past the frame to the rim
// of the element).
struct LensCrackNet
{
    std::vector<CrackSeg> segs;
    int   cracks = 0;      // primary fractures open so far
    std::array<size_t, kCrackCount> crackEnd{};   // segs.size() once crack k (and its branches) ran
    float rho    = 0.0f;   // footprint radius, px
    CrackGeom geom;
};

// Primary cracks open: s.crackCount when the effect system resolved it (the fracture event,
// PostEffects.h), else counted from the running tidal peak (the older rule).
inline int LensCracksOpen(const PostProcessSettings& s)
{
    if (s.crackCount >= 0) return s.crackCount < kCrackCount ? s.crackCount : kCrackCount;
    const float peak = CamTidalPeak(s);
    int n = 0;
    while (n < kCrackCount && peak > kCrackThreshold[n]) ++n;
    return n;
}

LensCrackNet BuildLensCrackNet(const PostProcessSettings& s, int w, int h);

// Hash of everything BuildLensCrackNet + BuildLensCrackField read (0 = no crack): equal
// keys give identical fields, so a caller can keep a field until the key changes.
uint64_t LensCrackKey(const PostProcessSettings& s, int w, int h);

// What each pixel's footprint holds, on a grid of `step` px texels (bilinear between).
struct LensCrackField
{
    int   qw = 0, qh = 0, step = 4;
    int   nFrag = 0;
    std::array<Vec2, kCamMaxFrags> shift{};   // image shift of each fragment, px
    std::vector<float> weight;    // qw*qh*kCamMaxFrags: area share of each fragment
    std::vector<float> scatter;   // qw*qh*kCrackBins: fraction of the light hitting a crack face, by orientation
    std::array<float, kCrackBins> binTotal{};
    float glowTexels = 1.0f;      // reach of the reflected glow, field texels (scatter kernel)
    bool Active() const { return nFrag > 0; }
};

void BuildLensCrackField(const LensCrackNet& net, const PostProcessSettings& s, int w, int h,
                         LensCrackField& out);

// Pixel (px,py): fragment shifts/weights and the direct-light factor.
CamCrackSample SampleLensCrack(const LensCrackField& f, int px, int py);

// Spectrum (nx*ny, origin at 0,0) of the crack-face PSF for one orientation bin and one
// channel (0 R, 1 G, 2 B) on the field grid; energy 1 within `reach` texels.
// `texelsPerHeight` sets the physical scale (texels per frame height), `glowTexels` the
// reach of the reflected glow.
void BuildCrackKernel(int bin, int ch, size_t nx, size_t ny, int reach, float texelsPerHeight,
                      float glowTexels, std::vector<Cplx>& out);

} // namespace bhr::post
