# VHS

The VHS stage records the graded picture to a VHS tape and plays it back. It is not an
image filter that draws "VHS artefacts": every stage of a real deck is simulated as an
analog signal, and every visible defect (chroma smear, noise, dropouts, wobble, the head
switch at the bottom of the frame, colour loss) comes out of a simulated cause.

It is part of the post grade (see [Post-processing](Post-Processing.md)): the last stage
of the chain, after the tone map, film grain and the camera and link failures. It takes
the display-referred picture (what a camera's video output would carry) and returns the
played-back picture at the same size. It runs on the CPU (the reference) and in the GPU
post chain (live Post FX, VR, `PostProcessor --gpu`), from one shared implementation:
`Shaders/Post/PostVhs.hlsli` (constants and `VhsFrame` in `PostVhsFrame.hlsli`, stages 0-3 in
`PostVhsRecord.hlsli`, stages 4-14 in `PostVhsPlayback.hlsli`), with the host side in `Source/PostProcessCore/Vhs.{h,cpp}`.

## Quick start

```
PostProcessor f_00300.exr vhs_00300.exr --png vhs.png --frame 300 --vhs 0.3
PostProcessor f_00300.exr dub_00300.exr --png dub.png --frame 300 --vhs 1 --vhs-speed ep --vhs-generations 3
PostProcessor --sequence frames vhs --vhs 0.5 --vhs-format pal
```

In the app: Post FX page or render-mode Post-process step, **Effects and drivers**,
group **Recording**: tick the **VHS tape (wear)** row and set the wear; the
**VHS deck and tape** node under it holds the other settings.

The wear is the effect's max strength, so the stage is skipped when the wear (after the
effect's response) is 0. For an almost fresh tape use a small value such as 0.05.

## Settings

| CLI option | Panel | JSON key | Default | Range | Meaning |
|---|---|---|---|---|---|
| `--vhs W` | VHS tape (wear) | `vhsEnable`, `vhsWear` | off, 0.3 | 0..4 (panel 0..2) | Enable, with tape and head wear W: 0.3 a used tape, 1 worn, 2 wrecked. |
| `--vhs-format F` | Format | `vhsFormat` | `ntsc` (0) | `ntsc` (0), `pal` (1) | The video standard (see below). |
| `--vhs-speed S` | Tape speed | `vhsSpeed` | `sp` (0) | `sp` (0), `lp` (1), `ep` or `slp` (2) | Slower speeds write narrower tracks: less signal, more noise and crosstalk. |
| `--vhs-generations N` | Generations | `vhsGenerations` | 1 | 1..5 | 1 = the original tape, 2 = a dub of it, and so on. |
| `--vhs-tracking T` | Tracking | `vhsTracking` | 0 | -1..1 | The tracking control: the playing head off the track centre, in track pitches. |
| `--vhs-tension X` | Tension skew | `vhsTension` | 1 | panel 0..10 | Record/play tape tension mismatch, times the default: the top of the picture bends (flagging). |
| `--vhs-jitter X` | Time base error | `vhsJitter` | 1 | panel 0..10 | Drum and motor jitter of both decks, times the default: lines wobble sideways. |
| `--vhs-head-switch L` | Head switch | `vhsHeadSwitch` | 6.5 | 0..40 (panel 0..20) | Where the heads switch, in lines before vertical sync; above about 4 the switch shows at the bottom of the picture. |
| `--vhs-sharpness S` | Sharpness | `vhsSharpness` | 0.5 | panel 0..2 | The playback detail enhancer (peaking with coring). |
| `--vhs-clog C` | Head clog | `vhsHeadClog` | 0 | 0..1 | Oxide on the second video head: every other field goes noisy, then to snow. |
| `--vhs-noise X` | Noise | `vhsNoise` | 1 | panel 0..4 | Tape and head noise, times the default. |
| `--vhs-display D` | Display | `vhsDisplay` | `tv` (0) | `tv` (0), `tbc` (1) | `tv`: a TV's horizontal PLL (a flywheel that follows the sync slowly, so jitter and bends show). `tbc`: a line time base corrector (every line starts at its own sync; only what happens within a line remains). |
| `--vhs-seed N` | Tape seed | `vhsSeed` | 1 | | Which decks and tape. |

In JSON the choices are integers (the numbers in brackets). The effect's response key is
`vhs` (see [Post-processing](Post-Processing.md#effects-drivers-and-events)); by default
it follows `one`, so the wear is constant, but it can follow any driver.

The result is a pure function of the settings, the frame index (`--frame`, which picks
the fields) and the seed, so a frame graded alone equals the same frame of a sequence.

## Formats and speeds

| | NTSC | PAL |
|---|---|---|
| Lines (active per field) | 525 (240) | 625 (288) |
| FM luma, sync tip to white | 3.4 to 4.4 MHz | 3.8 to 4.8 MHz |
| Colour-under carrier | 40 fH, about 629 kHz | 40.125 fH, about 627 kHz |
| Colour-under phase | rotated +-90 degrees per line, by head | second head rotated -90 degrees per line |
| Crosstalk-cancelling comb | 1H | 2H |
| Setup, burst | 7.5 IRE setup, burst recorded +6 dB | no setup |
| SP track pitch, writing speed | 58 um, 5.8 m/s | 49 um, 4.85 m/s |
| Display decode | | the TV averages chroma over two lines |

The signal is sampled at 8 times the colour subcarrier. LP halves the track pitch and EP
thirds it; at LP and EP the heads are a four-head deck's narrow heads (at least 26 um), so
they overlap the neighbouring tracks, and the record side uses more non-linear emphasis.

## What wear changes

- Head-to-tape spacing (pole recession of a worn head): a Wallace spacing loss that
  takes away the high frequencies, so detail softens and the FM carrier weakens.
- Tape defects (oxide pits, shedding, debris): their density grows with the square of
  the wear. Each lifts the head for a moment: a dropout.
- Time base error: drum jitter and slow wander grow with the wear.
- Tension skew and track curvature grow with the wear.
- Tape noise grows with the wear. The noise is calibrated to the luma S/N of real decks:
  about 45 dB for a fresh SP tape, about 40 dB worn, a few dB worse at LP and EP.

## What is simulated

In order, per frame (two interlaced fields):

1. **Camera to Y/C.** The picture becomes video R'G'B' at gamma 2.2 (each pixel is converted
   from the grade's gamma, so the app's linear image and the CLI's 2.2-encoded one record the
   same; the result is converted back), then luma with sync, setup and blanking, and
   baseband chroma with the colour burst on the back porch (with the PAL V switch). The
   interlaced raster samples the image through a vertical aperture.
2. **Record electronics**, per line. Luma: low-pass filter, non-linear emphasis, linear
   pre-emphasis (about 14 dB), white and dark clip, then the FM modulator (phase
   continuous along the track) and a high-pass that clears the colour-under band.
   Chroma: band limit, burst emphasis (NTSC), and heterodyne down to the colour-under
   carrier with the per-head phase rotation, locked to the input's H sync. Both go
   through the saturating tape write.
3. **Tape and heads**, per sample. The head response (gap loss and spacing loss with
   the head's wear, clog and the tape defects at that position); the neighbouring tracks
   picked up through the azimuth loss of the +-6 degree heads; the head's lateral
   position (tracking) deciding how much of each track it covers; tape and head noise.
4. **Playback.** The time base of both decks (drum jitter, eccentricity, tension skew,
   head mounting offsets) as a warped read of the track. The head switch near the bottom
   of the field moves the read to the next track and the other head. RF filters and
   peaking equaliser, limiter and FM demodulator (at low carrier-to-noise it slips: white
   or black clicks), post-demodulation low-pass, de-emphasis (linear and non-linear),
   the dropout compensator (an envelope detector that substitutes the line above while
   the carrier is lost), and the detail enhancer. Chroma: colour-under extraction,
   up-conversion with an AFC locked to the played-back H sync, APC and ACC on the burst,
   the comb that cancels the adjacent-track crosstalk, and the colour killer when the
   burst is lost in noise or a dropout.
5. **Generations.** Each dub re-records the previous playback output, time base errors
   and noise included, with its own decks and tape.
6. **Display.** The TV's horizontal PLL (or a line time base corrector) finds each line
   start from the sync; the lines are sampled there, decoded from Y/C to RGB, and the
   interlaced frame is resampled to the image size.

The output is clamped to 0..1: whatever the tone map left above display white does not
survive the tape.
