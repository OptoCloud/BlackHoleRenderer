# Post-processing

The renderer produces a linear, scene-referred HDR image. Turning it into a picture
(exposure, tone map, bloom, lens flare, grain, camera artefacts) is a separate step that
never changes the render itself.

**House rule: post never touches a raw render.** The PostProcessor CLI refuses to write
over its input and stores the graded image as a separate `post` layer next to the
untouched raw pixels; the GUI's CPU grade is saved the same way. The raw linear data is
always kept.

There are three places post-processing happens:

| Where | Code | Runs on | Used for |
|---|---|---|---|
| Live post FX (Adjustments, **Post FX** page) | `Source/App/VRPostFX.*` | GPU, every frame | The progressive preview and the VR eyes. |
| Render mode, **Post-process** step | `Source/PostProcessCore` + `Source/PostProcessBackend` (CPU) | CPU, once per converged frame | Grading a finished full render in the GUI. |
| `PostProcessor` CLI | `Source/PostProcessor/main.cpp` | CPU | Grading EXR files from headless jobs, stills and sequences. |

The render-mode grade and the CLI share one implementation (`PostProcessCore`), so the
same settings give the same result in both. Only a CPU backend exists. `FlareLab` is a
separate tool for developing the lens effects on synthetic scenes.

## Live post FX (GPU)

Adjustments (Tab), **Post FX** page. Off by default ("Enable post FX"). On the desktop it
applies to the progressive preview; in VR it runs per eye (see [VR](VR.md)).

| Setting | Range | Default |
|---|---|---|
| Tonemap | None, Reinhard, ACES, AgX | ACES |
| Exposure EV | -6..6 stops | 0 |
| Bloom | on/off | on |
| Threshold, Knee | 0..4, 0..1 | 1.0, 0.5 |
| Intensity | 0..2 | 0.5 |
| Scatter | 0..1 | 0.85 (wider halo when higher) |
| Grain | on/off | off |
| Strength, Grain chroma | 0..0.2, 0..1 | 0.04, 0.15 |

The bloom here is a bright-pass mip pyramid. In VR both eyes get the same grain at the
same screen position so it fuses instead of shimmering. The settings are saved in
`user/settings.json` (section `post`) and in scenario files (`livePost`).

## CPU grade in render mode

Render mode (R) has three steps: Set up, Render, Post-process. The **Post-process** step
grades the converged frame with `PostProcessCore` when "Enable CPU post-process" is on.
It re-grades once per convergence; while the camera moves, the live GPU tone map shows
instead.

The panel exposes the same groups as the CLI options below: tone map, exposure and an
extra gamma, bloom (model, lens halo radius, diffraction, threshold, knee, scatter), lens
dust and smudges, the physically based flare (aperture, diffraction, ghosts, coating
tint, anamorphic streak, auto point sources, point lights), film grain, and camera
realism (lateral CA, vignetting, sensor noise). The camera stress effects are CLI only.

**Save EXR** writes the render with the grade added as a `post` layer when the grade is
on and current; the base channels stay the raw render. See
[Headless rendering](Headless-Rendering.md#exr-output) for the layer list.

## PostProcessor CLI

```
PostProcessor <input.exr> <output.exr> [options]
```

- Reads the input's base RGBA channels, grades them, and writes a new two-layer EXR: the
  base channels are the untouched raw input, the `post` layer is the graded result (both
  RGBA half). The output's header comment is `PostProcessor grade`; the input's metadata
  is not copied.
- The output path must differ from the input; otherwise it refuses and exits with 1.
  Any error exits with 1, success with 0.
- `--png PATH` also writes an 8-bit PNG of the graded layer.

Examples:

```
PostProcessor render.exr render_graded.exr --png render.png
PostProcessor render.exr render_flat.exr --png flat.png --tonemap none --no-bloom
PostProcessor frame_00042.exr graded_00042.exr --flare --grain --frame 42
PostProcessor frame_00042.exr stressed_00042.exr --stress-from-metadata --png stressed.png
```

### Tone map and exposure

| Option | Default | Meaning |
|---|---|---|
| `--exposure EV` | 0 | Exposure in stops. |
| `--tonemap OP` | `aces` | `none`, `reinhard`, `aces` or `agx`. |
| `--gamma G` | 2.2 | Output gamma encode; `<= 0` disables it. |

### Bloom

Two models:

- **lens** (default): the image is convolved with the lens point spread function, a
  glare halo plus the diffraction spikes of the aperture. Physically, every pixel
  scatters, not only those above a threshold.
- **pyramid**: the classic bright-pass blur over mip levels (the same kind the live GPU
  post uses).

| Option | Default | Meaning |
|---|---|---|
| `--no-bloom` | bloom on | Disable bloom. |
| `--bloom-model M` | `lens` | `lens` or `pyramid`. |
| `--bloom-intensity V` | 0.05 | |
| `--bloom-halo V` | 0.004 | Lens: glare halo core radius, in frame heights. |
| `--bloom-threshold V`, `--bloom-knee V`, `--bloom-scatter V` | 1.0, 0.5, 0.85 | Pyramid only. |

### Lens flare, diffraction and ghosts

Off by default (`--flare`). The aperture shape drives both the diffraction starburst and
the ghost shapes.

| Option | Default | Meaning |
|---|---|---|
| `--flare` | off | Enable the flare layer. |
| `--flare-intensity V` | 0.15 | Master mix of the flare layer. |
| `--aperture-blades N` | 7 | Iris blade count, 0 = round. |
| `--aperture-rotation V` | 0 | Radians. |
| `--aperture-roundness V` | 0.10 | 0 = polygon, 1 = circle. |
| `--aperture-curvature V` | 0.20 | Blade bulge, 0..1. |
| `--no-diffraction` | on | Disable the starburst. |
| `--diffraction-scale V`, `--diffraction-strength V` | 0.55, 1.0 | Spike size and strength. |
| `--diffraction-softness V` | 0.035 | Aberration blur of the spikes, growing with distance from their centre; 0 = ideal lens. |
| `--no-ghosts` | on | Disable lens ghosts. |
| `--ghost-strength V` | 0.6 | |
| `--ghost-source S` | `image` | `image`: ghosts of the whole image, flipped and scaled through the centre and blurred by the iris (extended shapes give soft ghosts, not crisp points). `points`: ghosts of the point lights only. |
| `--ghost-dispersion V` | 0.30 | Coating tint spread. |
| `--flare-light U V R G B` | none | Add an explicit point light (repeatable). |
| `--flare-auto-sources` | off | Also detect unresolved point sources in the HDR; extended or elongated light is rejected. |
| `--flare-threshold V`, `--flare-sources N` | 2.0, 8 | Auto-source luminance cutoff and maximum count. |
| `--anamorphic-streak V` | 0 | Horizontal blue streak strength, 0 = off. |
| `--streak-length V` | 0.6 | Streak half-width in frame heights. |

### Lens dirt

| Option | Default | Meaning |
|---|---|---|
| `--lens-dust V` | off | Dust on the front element; 1 = about 2000 grains. |
| `--lens-smudge V` | off | Fingerprint smudges on the front element, strength. |
| `--lens-dirt-seed N` | 7 | Which dust and smudge pattern. |

### Film grain

| Option | Default | Meaning |
|---|---|---|
| `--grain` | off | Enable. |
| `--grain-strength V` | 0.06 | |
| `--grain-clump V` | 1.8 | Cluster size; above 1 is coarser. |
| `--grain-chroma V` | 0.12 | Chroma noise as a fraction of luma. |
| `--grain-seed N` | 42 | |
| `--frame N` | 0 | Frame index; animates grain and stress across a sequence. |

### Camera realism

All off by default.

| Option | Meaning |
|---|---|
| `--lateral-ca PX` | Lateral colour: red-blue split at the frame corner, in pixels per 1080 rows. |
| `--vignette V` | Natural cos^4 falloff, 0..1 mix of the full law. |
| `--vignette-fov DEG` | Vertical field of view for the vignette. Default: the render's own `camera.fovYDeg` from the EXR header, else 60. |
| `--sensor-noise GAIN` | Sensor shot and read noise at this ISO gain over base (1 = clean base ISO, 8 = about ISO 800, 32 = very noisy). |
| `--read-noise E` | Read noise in electrons rms (default 3). |

### Camera stress and failure

Physical failures of a camera near a black hole. Each strength is 0..1 or more; 0 is off
(and bit-identical to no stress step), about 0.3 to 0.5 is tasteful, 1 is severe.

| Option | Meaning |
|---|---|
| `--radiation S` | Particle hits: hot pixels, tracks, small blooms (in HDR, before the tone map). With the physical style also register upsets: a gain, black level or ADC bit step held for some frames, then a black reset frame. |
| `--tidal-ca S` | Tidal chromatic aberration, red out and blue in (HDR, before the tone map). |
| `--tidal-axis DEG` | Make the tidal CA an anisotropic stretch along this screen axis (0 = +x, counter-clockwise); default radial. |
| `--thermal S` | Hot sensor: raised grainy dark floor, hot and dead pixels, blinking pixels, row noise, a drifting supply band. Also drives `--link` unless that is given. |
| `--link S` | Transport and codec failures: lost, repeated and zeroed lines, sheared and rolled frames, Bayer colour slips, lost H.264 slices that smear until the keyframe, JPEG desync. |
| `--glitch-style S` | `physical` (default), `camera` (the classic look from causes inside the camera: tidal optics and lens cracks, heat, radiation upsets, dose damage) or `classic` (the original banding, dropouts and garbage rectangles, all from `--thermal`). |
| `--stress-seed N` | Per-frame randomness seed (default 0). |

### VHS tape

The recording medium: the graded frame is recorded to VHS and played back, simulated as
signals rather than as an image filter.
It runs last in the chain, after the camera and link effects. Each frame is encoded to a
composite signal (two interlaced fields, sampled at 8 x the colour subcarrier) and goes
through the deck. Recording:

- FM luma on the tape, with pre-emphasis.
- Colour-under chroma, about 629 kHz NTSC or 627 kHz PAL.

Tape and heads:

- Spacing loss, tape and head noise, and dropouts from oxide defects.
- Head clog, and tracking error with crosstalk from the next track.
- Tension skew and drum time base error (wow and per-line jitter).
- The head switch a few lines before V sync.

Playback:

- RF equaliser and limiter, FM demodulation and de-emphasis.
- Dropout compensation that repeats the line above.
- AFC and APC burst loops, with the comb filter that cancels crosstalk, and ACC with a
  colour killer.
- Playback detail enhancer.

The TV's sync separator and line PLL then decode the signal back to RGB. Each generation
re-records the previous playback. The result is deterministic per frame (seeded by
`--frame` and `--vhs-seed`), so a frame graded alone equals the same frame of a sequence.
It runs on the CPU and in the GPU post chain (`--gpu`, about 20 ms at 720p for one generation).

| Option | Default | Meaning |
|---|---|---|
| `--vhs W` | off | Enable, with tape and head wear W (0 fresh, 0.3 a used tape, 1 worn, 2 wrecked). |
| `--vhs-format F` | `ntsc` | `ntsc` or `pal`. |
| `--vhs-speed S` | `sp` | `sp`, `lp` or `ep` (also `slp`): narrower tracks, less signal, more crosstalk. |
| `--vhs-generations N` | 1 | 1 = the original tape, 2 = a dub of it, up to 5. |
| `--vhs-tracking T` | 0 | Head offset from the track centre, in track pitches (-1..1). |
| `--vhs-tension V` | 1 | Record/play tension mismatch (skew at the head switch), times the default. |
| `--vhs-jitter V` | 1 | Drum and capstan time base error, times the default. |
| `--vhs-head-switch L` | 6.5 | Head switch point, lines before V sync (0..40). |
| `--vhs-sharpness V` | 0.5 | Playback detail enhancer. |
| `--vhs-clog V` | 0 | Second head clogged with oxide, 0..1. |
| `--vhs-noise V` | 1 | Tape and head noise, times the default. |
| `--vhs-display D` | `tv` | `tv` (a TV's sync separator and line PLL) or `tbc` (a line time base corrector). |
| `--vhs-seed N` | 1 | Which decks and tape. |

The JSON keys are the same names in camel case (`vhsEnable`, `vhsWear`, `vhsFormat`,
`vhsSpeed`, `vhsGenerations`, ...). In the app, the effect row is **VHS** in the Recording
group, with a **VHS deck and tape** node for the settings.

```
PostProcessor f_00300.exr vhs_00300.exr --png vhs.png --frame 300 --vhs 0.3
PostProcessor f_00300.exr dub_00300.exr --png dub.png --frame 300 --vhs 1 --vhs-speed ep --vhs-generations 3
```

### Stress from the render's telemetry

`--stress-from-metadata` reads the input EXR's JSON header (written by `--render-still`
and `--render-sequence`; see [Timeline](Timeline.md#telemetry)) and sets the stress from
the physics the camera went through:

| Stress | From | Mapping (saturates at 1.5) |
|---|---|---|
| radiation | `radiationFlux_Wm2` (F) | `log10(F/F0) / log10(F1/F0)`, `--flux-range F0 F1`, default 1361 to 1e7 W/m^2 |
| tidal-ca | `tidal_g` (g) | `log10(g/G0) / log10(G1/G0)`, `--tidal-range G0 G1`, default 0.01 to 10 Earth g |
| thermal | `temperatureK` (T) | `(T - T0) / (T1 - T0)`, `--temp-range T0 T1`, default 330 to 500 K |
| tidal-axis | `tidalAxis` | Projected onto the camera's right/up plane; radial when it points within about 11 degrees of the view axis. |
| frame | `job.frame` | Sequence frame index. |

Explicit `--radiation`, `--tidal-ca`, `--tidal-axis`, `--thermal` and `--frame` win over
the metadata. A file without telemetry leaves the stress as given.

## Effects, drivers and events

Every effect is a feature with an **enable** switch, a **max** strength and a **response**
to the per-frame **drivers**: strength = max x response. One-time **events** (the lens
fracture) fire once and their result persists. The model lives in
`PostProcessCore/PostEffectTypes.h` and `PostEffects.h` and is part of the one
`PostProcessSettings` (JSON keys `fxResponse` and `events`, plus one key per max/enable).
The live preview, VR and export all grade `ResolvePostFrame(settings, drivers)`, so they
cannot drift.

**Drivers**: `radiation`, `tidal`, `thermal`, `gload`, `speed`, `thrust`, `time` and the
constant `one`, each also as `.peak` (running maximum) and `.int` (time integral; `dose` =
`radiation.int`). From telemetry they use the mapping in the table above (g-load: log of
`properAccel_g` over 1 to 100 g). The history kinds are replayed from the first frame of
the sequence, so any frame graded alone equals the same frame of a sequence grade. A frame
with no sequence estimates them: peak = value, integral = 8 s x value.

**Responses**: up to four terms `gain x max(driver - threshold, 0)^exponent`, combined by
sum, max or product. Defaults reproduce the grade before the effect system: static effects
follow `one`; tidal optics, radiation and heat follow their own driver with max 1; the
link follows `thermal`; dose damage follows `dose`.

**Events**: the lens fracture fires when a driver first passes a threshold (default
`tidal.peak` > 0.90) or at a time; at least `initial` cracks open then, more as the
severity driver (default `tidal.peak`) passes 0.96, 1.08 and 1.20. Each crack keeps the
screen tidal axis of the frame it formed in.

| Option | Meaning |
|---|---|
| `--effects FILE` | The grade as JSON (a post settings object, or one under `post` in a timeline or `livePost` in a scenario). Other flags override it. |
| `--drivers FILE` | Per-frame drivers: `{"fps":24,"frames":[{"radiation":..,"tidal":..,"thermal":..,"gload":..,"speed":..,"thrust":..,"axis":rad or "radial"}]}` or a bare array (`tidalCA` = `tidal`). `--frame N` picks the frame. |
| `--sequence IN OUT` | Grade every `*.exr` of IN into OUT: drivers from `--drivers`, else each frame's telemetry with `--driver-art FILE` values on top; `--write-drivers FILE`, `--format png`, `exr` or `both`, `--first`/`--last`, `--jobs N`, `--gpu`, `--no-motion`. |
| `--print-resolved` | Print the frame's resolved strengths as the equivalent old flags. |

`--radiation`, `--tidal-ca` and `--thermal` now set this frame's drivers;
`--radiation-dose` and `--tidal-peak` pin `dose` and `tidal.peak`; `--fracture-axes`
sets the recorded crack axes; `--link S` is the link effect at max S following `one`.
The old command lines grade bit-identically.

In the app the post panel has an **Effects and drivers** section: each effect's row
(enable, max, the strength this frame) opens a compact response editor; the events; and
the drivers (the timeline telemetry under the camera, replayed from the timeline's first
frame like the rendered sequence, or manual values). A saved timeline carries the grade
(`post`).
## FlareLab

`FlareLab` is an interactive tool for developing the lens effects. It builds synthetic
HDR scenes on the CPU (a point grid, an offscreen sun, an extended disk, a plume, several
lights, a ramp), grades them with the same `PostProcessCore` CPU backend and shows the
result with an ImGui panel of all the settings. The flare is on by default in the lab.

| Variable | Effect |
|---|---|
| `FLARELAB_SCENE=<index>` | Starting scene, by index. |
| `FLARELAB_DUMP=<file.png>` | Write the graded scene to a PNG (once). |
| `FLARELAB_FRAMES=<n>` | Run this many frames, then exit. Combine with `FLARELAB_DUMP` for a headless capture. |
