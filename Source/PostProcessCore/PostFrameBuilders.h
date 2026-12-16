#pragma once

// PostProcessCore/PostFrameBuilders.h - what the host builds once per frame from the
// settings, for the CPU backend and for upload to the GPU chain: PostParams (the flat
// scalars the per-pixel math reads), the settings forms of the shared predicates, and the
// per-frame blocks of the failure styles (SensorUpsetAt, BuildLinkFrame, BuildCamOptics,
// BuildCamFrame; their structs are Shaders/Post/PostFrameTypes.hlsli). Defined in
// PostFrameBuilders.cpp, so this header carries no per-pixel code.

#include "PostProcessCore/PostSettings.h"

#include <cstdint>

namespace bhr::post {

// SensorUpset, LinkFrame, CamOptics, CamFrame (the GPU receives them in PostFrameGpu).
#include "Post/PostFrameTypes.hlsli"

// Bloom pyramid geometry, shared by the backend's allocation and dispatch.
inline constexpr int kBloomLevels = 5;

inline uint32_t BloomMipDim(uint32_t full, int level)
{
    uint32_t d = full;
    for (int i = 0; i <= level; ++i)
        d = (d + 1u) / 2u;
    return d > 1u ? d : 1u;
}

// The flat per-frame parameters the shared math reads.
PostParams MakePostParams(const PostProcessSettings& s);

// Settings overloads of the shared predicates (host-side decisions, once per frame).
bool     LensBloomActive(const PostProcessSettings& s);
float    BloomMix(const PostProcessSettings& s);
bool     PhysicalGlitch(const PostProcessSettings& s);
bool     CameraGlitch(const PostProcessSettings& s);
bool     CameraStressActive(const PostProcessSettings& s);
uint32_t StressFrameSeed(const PostProcessSettings& s);
float    LinkStrength(const PostProcessSettings& s);
float    CamDose(const PostProcessSettings& s);
float    CamTidalPeak(const PostProcessSettings& s);

// --------------------------------------------------------------------------
// Camera stress & failure. POST-PROCESSING ONLY: these effects are
// applied by the post-process backends for the PostProcessor CLI; they never
// touch the renderer or a raw render. A camera skimming a black hole takes
// three kinds of damage, each a separate per-pixel BHR_HD function run by the
// CPU backend. Every effect is gated on its strength > 0,
// so strength 0 runs exactly the pre-existing code path (bit-identical).
//
// Where each sits in the chain:
//   * Tidal chromatic aberration -> HDR, inside the composite, BEFORE the tone
//     map: each channel samples (bilinear) the HDR + bloom + flare at its own
//     stretched position (R magnified, B shrunk; or stretched along / squeezed
//     across tidalAxisAngle). It is an image-forming distortion, so it acts on
//     the optical image.
//   * Radiation hits -> HDR energy added in the composite BEFORE the tone map
//     (post-exposure units, so a hit's brightness does not depend on the
//     grade's exposure), NOT aberrated (they land on the sensor, after the
//     optics). The backend also adds them into a private copy of the input
//     that feeds the bloom pyramid (StageSensorHits), so hits bloom and grade
//     like real light. They never feed flare emitters (a sensor hit never went
//     through the lens), and the caller's input buffer is never modified.
//   * Thermal / power failure -> display image, at the very END (after grain),
//     since dead pixels, line dropouts and block dropouts are readout failures.
//
// Hits are generated on a cell grid: each cell owns a few candidate hits that
// exist with a probability set by the strength; a pixel gathers the 3x3
// neighbouring cells (the longest track is shorter than a cell). That keeps
// the work per pixel bounded and lets the same pure function run as a gather
// on the GPU and the CPU.
// --------------------------------------------------------------------------

// --- d) Physical style, sensor side (HDR, in the composite) -------------------
// What a hot, irradiated CMOS sensor does to the signal, after the optics and
// before the tone map :
//   * dark current doubles every ~7 C: a raised black floor, grainy because each
//     pixel has its own dark rate (DSNU), plus a FIXED map of hot pixels 10-1000x
//     the median that brighten - and so appear - as the sensor heats;
//   * dead pixels (fixed map, more with damage) read zero;
//   * random telegraph noise: a fixed set of pixels blinking between 2-3 levels;
//   * row noise: a fresh offset per row each frame (the column ADCs share one
//     reference) and a supply-ripple band beating with the line rate, drifting
//     from frame to frame. Additive, so they show in the shadows;
//   * radiation register upsets (SEU/SEFI, driven by stressRadiation): a gain or
//     black-level register flips, or an ADC bit sticks (contour bands), and the
//     image HOLDS that step for many frames until the camera resets (one black
//     frame) - step-and-hold, never per-frame jitter;
//   * shot + read noise (sensorNoiseEnable): Poisson in the signal.

// The register state of the camera this frame (one per frame, not per pixel).
SensorUpset SensorUpsetAt(const PostProcessSettings& s);

// --- e) Physical style, link side (display image, at the very end) ------------
// The image as it crossed a failing link and codec. The receiver and decoder
// behaviours are the documented ones:
//   * transport (MIPI CSI-2 / SpaceWire): a lost line either shifts everything
//     below up (contiguous DMA; the bottom keeps the previous frame), repeats the
//     last good line, or stays zero; a wrong line length shears the rest of the
//     frame diagonally with wrap-around (an odd pixel count also swaps the Bayer
//     phase -> green/magenta); lost frame sync rolls the image vertically with the
//     blanking interval as a black seam;
//   * raw domain: a Bayer phase slip swaps R/G and G/B for the rest of a run of
//     rows; a corrupted raw word demosaics into a small cross tinted the colour of
//     its filter site (never a random colour);
//   * codec (H.264 in 16x16 macroblocks, raster order): a lost slice is a run of
//     macroblocks starting mid-row, filled with grey (Y=U=V=128), dark green (a
//     zeroed buffer) or the previous frame (concealment), or the rest of the frame
//     when the decoder gives up; in the following P-frames it smears along
//     corrupted motion vectors until the next keyframe;
//   * JPEG desync: from one block to the end of its MCU row, wrong AC coefficients
//     (DCT basis stripes and checkers) and a drifting DC (brightness and colour).
// No previous frame is kept: "previous frame" content is the current one displaced
// by the camera's global motion, which is what it looks like for a moving camera.
// The frame's link events, drawn once per frame.
LinkFrame BuildLinkFrame(const PostProcessSettings& s, int w, int h);

// --------------------------------------------------------------------------
// Camera style (GlitchStyle::Camera): the classic failure look, each element
// given a cause inside the camera (optics + sensor + readout; no link, no codec).
//
//   tidal (stressTidalCA; stressTidalPeak = the highest so far) -> the OPTICS deform:
//     defocus growing with stress, astigmatism stretching points along the tidal
//     axis (sagittal/tangential, i.e. radial, when there is no axis), and past a
//     peak of ~0.9 the front element cracks (LensCrack.h: the crack is out of focus,
//     so it shows as a soft band where the fragments' images double and step, plus
//     diffraction streaks and haze from the crack faces). Crack geometry is fixed per
//     camera (stressSeed); cracks never close (they follow the peak, not the current
//     stress). The tidal CA of the other styles stays on top.
//   thermal -> the SENSOR and its readout: ripple on the ramp-ADC reference is a gain
//     error per row, so bands drift down the frame and a hum bar rolls (the classic
//     banding, now multiplicative in the raw signal); supply-sag flicker; temporal row
//     noise; dark current doubling every ~7 C with per-pixel DSNU (glowing grainy
//     shadows); shot + read noise growing as the conversion gain drops; dark charge
//     eats the full well, so bright light saturates, spills along its column
//     (blooming, computed by the backend) and clips hard; the readout clock slows,
//     so the rolling-shutter skew grows (when the camera motion is known).
//   radiation (rate) -> single-event effects in the READOUT, with heat-induced timing
//     faults (readout-fault strength q = max(radiation, thermal)): row-driver/address
//     upsets (a row reads black, a stuck ADC code, saturated, or another row's data),
//     a column-ADC bank losing its ramp partway along a row, line-memory bursts
//     (raw words corrupted in 8x2 cells over a bank-aligned window) - all for one
//     frame - and register upsets that LATCH a bank-aligned window (dead bank, stuck
//     code, gain step, or a bit-flipped read address = displaced copy) until the next
//     watchdog tick resets the camera (that frame is a dark frame). Plus the particle
//     hits shared with the other styles.
//   dose (integrated radiation, stressDose) -> PERMANENT damage: hot pixels (brighter
//     as it heats), dead and stuck pixels, defect columns (dead, hot or low gain,
//     often from a damaged pixel down). Each defect has a fixed per-site hash compared
//     against a threshold that rises with dose: the same sites stay bad, more join.
//
// Everything is a pure function of (pixel, frame, seed, strengths, dose, peak, camera
// motion): deterministic, and coherent in time because persistent things ignore the
// frame index and moving things advance with it.
// --------------------------------------------------------------------------
CamOptics BuildCamOptics(const PostProcessSettings& s, int w, int h);

CamFrame BuildCamFrame(const PostProcessSettings& s, int w, int h);

} // namespace bhr::post
