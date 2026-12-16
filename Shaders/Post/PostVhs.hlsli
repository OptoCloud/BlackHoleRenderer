// Post/PostVhs.hlsli - the VHS record/playback chain, simulated as signals, once for
// C++ (CpuPostProcessBackend, the reference) and HLSL (Post/PostVhs.hlsl, the GPU chain).
// Included by PostShared.hlsli; same common-subset rules (PostCompat.hlsli). Pure ASCII.
//
// RULE: no artifact is drawn. Every visible defect comes from a simulated
// cause; What is simulated, in order:
//   1. camera -> Y/C: the display image (R'G'B') becomes Y (IRE, with sync, setup, blanking)
//      and baseband chroma U + iV (burst on the back porch; PAL V switch). The interlaced
//      raster samples the image through a vertical aperture (camera / telecine vertical MTF).
//   2. record electronics, per line: luma LPF, non-linear emphasis, linear pre-emphasis
//      shelf, white/dark clip, FM modulator (phase continuous along the whole track),
//      HPF that clears the colour-under band; chroma band limit, burst emphasis (NTSC),
//      heterodyne to the colour-under carrier with the per-head phase rotation, locked to
//      the input's H sync; FM + colour-under through the saturating tape write.
//   3. tape and heads: per sample, the head response (gap loss, Wallace spacing loss with
//      the head's wear and oxide/debris defects at that tape position), the neighbour
//      tracks read through the azimuth loss, the playback head's lateral position
//      (tracking) setting how much of each track it covers, tape and head noise.
//   4. playback: the time base of both decks (drum jitter, eccentricity, tension skew,
//      head mounting offsets) as a warped read of the track; the head switch near the
//      bottom of the field moves the read to the next track and the other head; RF
//      filters and peaking EQ, limiter + quadrature FM demodulator (clicks emerge at low
//      C/N), post-demod LPF, de-emphasis (linear and non-linear), dropout compensator
//      (envelope detector + 1H substitution), detail enhancer; colour-under extraction,
//      up-conversion with an AFC locked to the played-back H sync and an APC/ACC on the
//      burst, 1H (NTSC) / 2H (PAL) comb that cancels the adjacent-track crosstalk.
//   5. generations: each dub re-records the previous playback output (time base errors,
//      noise and all) with its own decks and tape.
//   6. display: the TV's H PLL (or a line TBC) finds each line start from the sync; the
//      lines are sampled there, the PAL TV averages chroma over two lines, Y/C -> R'G'B',
//      the interlaced frame is resampled to the image.
//
// Work layout: one float buffer of kVhsPlanes planes, each 2 fields x L rows x N samples
// (rows = field lines lFirst .. lFirst + L - 1, contiguous so a filter can run on past the
// end of a line into the next), then kVhsLineArrays per-row scalars. Stages run as one of
// five thread shapes (sample, line, field, column, pixel); the CPU backend loops the same
// functions on its thread pool, the GPU dispatches them. Everything is a pure function of
// (settings, frame index, seed): a frame graded alone equals that frame in a sequence.

#ifndef POST_VHS_HLSLI
#define POST_VHS_HLSLI

#include "Post/PostVhsFrame.hlsli"

#include "Post/PostVhsRecord.hlsli"

#include "Post/PostVhsPlayback.hlsli"

#endif // POST_VHS_HLSLI
