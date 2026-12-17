# Post-processing

The renderer produces a linear, scene-referred HDR image. Turning it into a picture
(exposure, tone map, bloom, lens flare, grain, camera artefacts, a VHS recording) is a
separate step that never changes the render itself.

**Post never touches a raw render.** The PostProcessor CLI refuses to write over its
input. An EXR never holds a graded picture: the graded picture goes to a display file
(PNG), and an EXR output is the input carried through with the grade recorded in its header
([Image export](Image-Export.md)).

## Where post-processing runs

All of them grade one settings object (`PostProcessSettings` in
`Source/PostProcessCore/PostSettings.h`), resolved per frame against the drivers (see
[Effects, drivers and events](#effects-drivers-and-events)), so they cannot drift.

| Where | Runs on | Used for |
|---|---|---|
| **Post FX** page (Adjustments, Tab) | GPU, every frame (`Source/PostProcessGpu/GpuPostChain`) | The progressive preview, the full render while it traces, and each VR eye. |
| Render mode, step 3 **Post-process** | CPU, once per converged frame (`Source/PostProcessBackend`) | Grading a finished full render in the GUI (on screen; the saved EXR keeps the raw render only). |
| `PostProcessor` CLI | CPU by default, GPU with `--gpu` | Grading EXR files from headless stills and sequences. |
| `FlareLab` | CPU | Developing the lens effects on synthetic scenes (see [FlareLab](#flarelab)). |

The CPU grade is the reference. The GPU chain matches it to about one half-float step,
except for three things it leaves out (and says so when they are used): auto-detected
flare sources, whole-image ghosts (drawn as point ghosts instead), and light scattered
by the faces of a cracked lens. Images too large for the GPU lens FFT fall back to the
pyramid bloom there.

### How the chain is organised

The stages run in one fixed order, written once as data: `kPostStages` in
`Source/PostProcessCore/PostFramePlan.h`, one row per stage with its phase.

| Phase | Stages, in order |
|---|---|
| Linear (scene-referred HDR) | optics, smear (blooming spill), hits, bloom, flare |
| Display (after the tone map) | composite, grain, Classic failure, link, VHS |
| Output (8-bit sinks only) | dither |

A compile-time check keeps the table honest: no display stage before a linear one, and the
dither last. The dither is never run by the chain: the window, the VR eyes and PNG files
dither when they quantise to 8 bits, so EXR outputs stay undithered.

`PlanFrame(settings, w, h, caps, models)` makes every per-frame decision once, for both
backends: which stages run, pyramid or lens bloom, the per-frame blocks (camera optics and
frame, sensor registers, link events, VHS frame), and what the backend leaves out. A
backend describes itself by its `PostCaps` (auto sources, image ghosts, crack scatter, the
longest FFT, and whether grain and the Classic failure are fused into the composite pass,
as on the GPU, or run as their own steps, as on the CPU). The plan is pure, so its
decisions are tested on the CPU (`Tests/TestPostPlan.cpp`); the GPU's approximation notes
come from it.

## Grading in the app

The Post FX page and the render-mode Post-process step show the same controls on the
same settings: a change in one is a change in the other.

- **Post FX page**: "Enable post FX" (off by default; `BHR_VR_POST=1` starts with it on)
  turns on the GPU grade of the preview, of the full render while it traces, and of the
  VR eyes.
- **Render mode** (R), step 3 **Post-process**: "Enable CPU post-process" grades the
  converged frame on the CPU. It re-grades once per convergence; while the camera moves,
  the live view shows instead.
- **Save EXR** (render mode) writes the raw render (beauty and data parts); the CPU grade
  is not stored in it. See [Image export](Image-Export.md) for the layout.

Panel layout, top to bottom: Tonemap, Exposure EV (-4..4), Extra gamma (1..3); Bloom;
Lens (spike softness, dust, smudge); Lens flare; Film grain; Camera (lateral CA,
vignetting, sensor noise, crack shear, cracked glass); and **Effects and drivers** (every
effect's enable, max and response, the events, and the drivers). The option tables
below give each control's meaning and the matching CLI flag.

**Gamma.** In the app the grade defaults to an extra gamma of 1, because the sRGB
display already applies the display encode. The CLI defaults to 2.2, because it writes
files. Neither goes into an EXR.

**Where the settings are saved.** In `user/settings.json` (section `post`, plus `on` for
the Post FX switch), in scenario files (`livePost`), and in a timeline file saved from
the Timeline page (`post`; loading the timeline restores the grade). Vignetting follows
the camera's field of view automatically.

## PostProcessor CLI

```
PostProcessor <input.exr> <output.exr> [options]
PostProcessor --sequence <in_dir> <out_dir> [options]
```

- Reads the input's beauty (part `beauty` of a multi-part file, else the base RGB channels of
  an older single-part file) and grades it. The graded picture is display-referred, so it is
  written only as a display picture, never into an EXR ([Image export](Image-Export.md)):
  an output ending in `.png`, `.tif`/`.tiff`, `.jxl` or `.avif` is the graded picture; an
  `.exr` output is the input carried through (every part, attribute and the metadata) with
  the grade recorded in its header (`bhr:post`, plus `bhr:postSource`, `bhr:gradedPicture`
  and `bhr:gradedColorSpace`), and the graded picture goes to `--picture PATH`, or beside it
  with `--format F` (`out.exr` -> `out.png`), or to the legacy `--png`. With neither it
  prints a note that no picture was written.
- A display picture is encoded and tagged in its colour space (`--colorspace`, default
  sRGB; [Image export](Image-Export.md#display-pictures)), so the grade runs at gamma 1 for
  it unless `--gamma` is given (then an extra gamma before the colour space's curve; a
  `gamma` in an `--effects` file is overridden). For `rec2020-pq`, `rec2020-hlg` and `scrgb`
  the tone map rolls its highlights off to `--peak` / `--paper-white`.
- `--png PATH` is the legacy 8-bit PNG: untagged, encoded with `--gamma` (2.2), dithered
  before the rounding (triangular noise of one 8-bit step, seeded by `--frame`;
  `BHR_DITHER=0` turns it off, see [Output dither](Running.md#output-dither)). It cannot be
  combined with a display picture.
- The output path and the picture must differ from the input and from each other; otherwise it refuses.
- `PostProcessor --help` lists every option with its description and default (generated
  from the parser); with no arguments it prints the same list and exits with code 1.
- Options and the two paths may come in any order. A repeated option keeps its last value
  (`--flare-light` adds a light each time). Values are checked: a malformed number, an
  unknown name (`--tonemap filmic`) or a missing value is an error. Clamped options
  (`--jobs`, `--crack-shear`, the VHS ranges, the non-negative strengths) take an
  out-of-range value as the nearest limit.
- Exit codes: 0 success, 1 any error (bad arguments, unreadable input, write failure),
  2 `--gpu` found no usable GPU or failed.

Examples:

```
PostProcessor render.exr render.png
PostProcessor render.exr render_hdr.jxl --colorspace rec2020-pq --paper-white 203 --peak 1000
PostProcessor render.exr render_flat.exr --format tiff --tonemap none --no-bloom
PostProcessor frame_00042.exr graded_00042.png --flare --grain --frame 42
PostProcessor frame_00042.exr stressed_00042.exr --stress-from-metadata --png stressed.png
PostProcessor --sequence frames graded --effects timeline.json --format tiff+exr --jobs 4
```

### Run options

| Option | Default | Meaning |
|---|---|---|
| `--picture PATH` | none | Write the graded picture to this display file; the extension picks the format (`.png` 16-bit, `.tif`, `.jxl`, `.avif`). Single frame only; with a picture output it is not needed. |
| `--format F` | `png` | The picture's format (`png`, `tiff`, `jxl`, `avif`): with an EXR output, the picture is written beside it. For `--sequence` see below. |
| `--colorspace NAME` | `srgb` | The picture's colour space: `srgb`, `display-p3`, `lin-rec709`, `lin-rec2020`, `rec2020-pq`, `rec2020-hlg`, `scrgb`. A combination the format cannot tag is an error. Linear and scRGB TIFF / JPEG XL files are 32-bit float. |
| `--paper-white N`, `--peak N` | 203, 1000 | Nits for the HDR spaces (10..1000, 80..10000; the peak at least the paper white). |
| `--png PATH` | none | The legacy 8-bit PNG, untagged, encoded with `--gamma`, dithered (single frame only). |
| `--gpu` | off | Grade on the GPU (Vulkan 1.3; `BHR_GPU=<name>` picks the device). Prints the grade time. |
| `--effects FILE` | none | Load the grade from JSON (see [Settings files](#settings-files)). Every other flag overrides it, wherever it stands on the line. |
| `--frame N` | 0 | Frame index: animates grain, stress and VHS, and picks the frame of `--drivers`. |
| `--print-resolved` | off | Print the frame's resolved strengths as the equivalent direct flags. |

### Tone map and exposure

| Option | Panel | Default | Meaning |
|---|---|---|---|
| `--exposure EV` | Exposure EV | 0 | Exposure in stops. |
| `--tonemap OP` | Tonemap | `aces` | `none`, `reinhard`, `aces` or `agx`. |
| `--gamma G` | Extra gamma | 1 for a display picture, 2.2 for `--png` (app: 1) | Gamma encode of `--png`; for a display picture an extra gamma before the colour space's curve. `<= 0` disables it. |

### Bloom

Two models (panel: "Bloom model"):

- **lens** (default, "Lens (PSF convolution)"): the whole image is convolved with the
  lens point spread function, a glare halo plus the diffraction spikes of the aperture.
  Every pixel scatters in proportion to its energy, not only those above a threshold, so
  a bright disk throws the same starburst a star does; the flare then draws ghosts only.
- **pyramid** ("Bright-pass pyramid"): the classic bright-pass blur over mip levels.
  Each downsample centres its filter on a 2x2 block so a moving star keeps the same
  bloom energy as it crosses even and odd pixel positions.

| Option | Panel | Default | Meaning |
|---|---|---|---|
| `--no-bloom` | Bloom | on | Disable bloom. |
| `--bloom-model M` | Bloom model | `lens` | `lens` or `pyramid`. |
| `--bloom-intensity V` | Intensity | 0.05 | Lens: the fraction of light the halo moves. |
| `--bloom-halo V` | Halo radius | 0.004 | Lens: glare halo core radius, in frame heights. |
| `--diffraction-strength V` | Diffraction strength | 1.0 | Lens: strength of the spikes (shared with the flare starburst). |
| `--bloom-threshold V` | Threshold | 1.0 | Pyramid only. |
| `--bloom-knee V` | Knee | 0.5 | Pyramid only: soft-knee half-width. |
| `--bloom-scatter V` | Scatter | 0.85 | Pyramid only: wider halo when higher. |

### Lens flare, diffraction and ghosts

Off by default. The aperture shape drives both the diffraction starburst and the ghost
shapes. Flares come only from point lights: the explicit ones, plus auto-detected
unresolved sources when that is on. Extended light never flares.

| Option | Panel | Default | Meaning |
|---|---|---|---|
| `--flare` | Flare | off | Enable the flare layer. |
| `--flare-intensity V` | Flare intensity | 0.15 | Master mix of the flare layer. |
| `--aperture-blades N` | Blades | 7 | Iris blade count (0..16), 0 = round. |
| `--aperture-rotation V` | Rotation | 0 | Radians. |
| `--aperture-roundness V` | Roundness | 0.10 | 0 = polygon, 1 = circle. |
| `--aperture-curvature V` | Blade curvature | 0.20 | Blade bulge, 0..1. |
| `--no-diffraction` | Diffraction | on | Disable the starburst. |
| `--diffraction-scale V` | Streak size | 0.55 | Spike size, fraction of the frame height. |
| `--diffraction-strength V` | Streak strength | 1.0 | Spike strength. |
| `--diffraction-softness V` | Spike softness | 0.035 | Aberration blur of the spikes, growing away from the source; 0 = ideal lens. |
| `--no-ghosts` | Ghosts | on | Disable lens ghosts. |
| `--ghost-source S` | Ghost source | `image` | `image` ("Whole image"): every ghost applied to the whole picture, flipped and scaled through the centre and blurred by the iris, so a star gets crisp iris blobs and the disk a faint mirrored veil. `points` ("Point lights"): ghosts of the point lights only. |
| `--ghost-strength V` | Ghost strength | 0.6 | |
| `--ghost-dispersion V` | Coating tint | 0.30 | Spread of the per-ghost coating tint. |
| `--anamorphic-streak V` | Anamorphic streak | 0 | Horizontal blue streak strength, 0 = off. |
| `--streak-length V` | Streak length | 0.6 | Streak half-width in frame heights. |
| `--flare-light U V R G B` | Point lights | none | Add an explicit point light at screen UV with a linear colour (repeatable). The panel has "Add at center" and "Clear". |
| `--flare-auto-sources` | Auto point sources | off | Also detect unresolved (about 2 px or smaller) point sources in the HDR. |
| `--flare-threshold V` | Source threshold | 2.0 | Auto-source luminance cutoff (after exposure). |
| `--flare-sources N` | Auto sources | 8 | Maximum number of auto sources. |

### Lens dirt

Dirt on the front element acts through the point spread function, on every source alike.

| Option | Panel | Default | Meaning |
|---|---|---|---|
| `--lens-dust V` | Lens dust, Dust amount | off (0.5 when on) | Opaque grains: a wide faint haze around bright things. 1 = about 2000 grains. |
| `--lens-smudge V` | Fingerprint smudge, Smudge strength | off (0.6 when on) | Fingerprint ridges: soft curved streaks of glare. |
| `--lens-dirt-seed N` | Dirt pattern | 7 | Which dust and smudge pattern. |

### Film grain

Applied in display space, after the tone map.

| Option | Panel | Default | Meaning |
|---|---|---|---|
| `--grain` | Grain | off | Enable. |
| `--grain-strength V` | Strength | 0.06 | |
| `--grain-clump V` | Clump | 1.8 | Cluster size; above 1 is coarser. |
| `--grain-chroma V` | Grain chroma | 0.12 | Chroma noise as a fraction of luma. |
| `--grain-seed N` | | 42 | |

### Camera realism

The optics and the sensor of a real camera. All off by default.

| Option | Panel | Meaning |
|---|---|---|
| `--lateral-ca PX` | Lateral CA (px) | Lateral colour: red-blue split at the frame corner, in pixels per 1080 rows (real lenses about 0.5 to 3). |
| `--vignette V` | Vignetting | Natural cos^4 falloff, 0..1 mix of the full law. |
| `--vignette-fov DEG` | | Vertical field of view for the vignette. Default: the render's own `camera.fovYDeg` from the EXR header, else 60. The app uses its camera's. |
| `--sensor-noise GAIN` | Sensor noise, ISO gain | Photon shot noise plus read noise at this ISO gain over base (1 = clean base ISO, 8 = about ISO 800, 32 = very noisy). |
| `--read-noise E` | Read noise (e-) | Read noise in electrons rms (default 3). |

### Camera stress and failure

Physical failures of a camera near a black hole. Each strength is 0..1 or more; 0 is off
(and bit-identical to no stress step), about 0.3 to 0.5 is tasteful, 1 is severe. The
randomness is deterministic from `--stress-seed` and `--frame`.

`--radiation`, `--tidal-ca` and `--thermal` set this frame's **drivers**; with the default
responses (max 1, following the driver) that is the strength. In the panel these are the
rows of the **Camera failure** group (Tidal optics, Radiation, Heat, Link / codec, Dose
damage, Lens crack) and the **Failure style** combo.

| Option | Meaning |
|---|---|
| `--glitch-style S` | `physical` (default): real sensor, link and codec failures. `camera`: the classic look from causes inside the camera only (tidal stress defocuses, adds astigmatism along the tidal axis and cracks the lens; heat drives readout banding, dark current, noise, blooming and clipping; radiation drives row, bank and register upsets held until a watchdog reset; the dose leaves hot, dead and stuck pixels and defect columns). `classic`: the original banding, dropouts and garbage rectangles, all from `--thermal`. |
| `--radiation S` | Particle hits: hot pixels, tracks, small blooms (in HDR, before the tone map). With the physical style also register upsets: a gain, black level or ADC bit step held for some frames, then a black reset frame. |
| `--tidal-ca S` | Tidal chromatic aberration, red out and blue in (HDR, before the tone map). |
| `--tidal-axis DEG` | Make the tidal CA an anisotropic stretch along this screen axis (0 = +x, counter-clockwise); default radial. |
| `--thermal S` | Hot sensor: raised grainy dark floor, hot and dead pixels, blinking pixels, row noise, a drifting supply band. Also drives the link (its default response follows `thermal`). |
| `--link S` | Physical style only. Transport and codec failures: lost, repeated and zeroed lines, sheared and rolled frames, Bayer colour slips, lost H.264 slices that smear until the keyframe, JPEG desync. Sets the link to a fixed strength S. |
| `--stress-seed N` | Per-frame randomness seed (default 0). |
| `--radiation-dose D` | Camera style: the radiation integrated so far, strength x seconds (permanent damage grows with it). Default: estimated as 8 x the current radiation. |
| `--tidal-peak P` | Camera style: the highest tidal strength so far (cracks stay open). Default: the current tidal value. |
| `--fracture-axes A0,A1,A2,A3` | Camera style: the screen tidal axis, in degrees, when each crack formed, so the cracks stay fixed; `radial` = tension along the view, `-` = unknown (the current axis). |
| `--crack-shear X` | Camera style ("Crack shear"): how far the cracked fragments shift their images (0..10, default 2.5). |
| `--crack-site lens\|cover` | Camera style ("Cracked glass"): `lens` (default) cracks an element near the stop (no visible line; each piece forms its own displaced copy of the frame, plus flare from the crack faces); `cover` cracks the flat cover glass over the sensor (soft crack lines where the image steps). |
| `--motion-prev EXR` | Camera style: the previous frame's render; its camera header gives the rotation for the rolling-shutter skew. |
| `--readout F` | Camera style: readout time over frame time when cool (default 0.5; it triples at thermal 1). |

### Stress from the render's telemetry

`--stress-from-metadata` reads the input EXR's JSON header (written by `--render-still`
and `--render-sequence` when the timeline carries telemetry; see
[Timeline](Timeline.md#telemetry)) and sets the drivers from the physics the camera went
through. The same mapping feeds the app's drivers (panel: Drivers, "Telemetry mapping").

| Driver | From | Mapping (saturates at 1.5) |
|---|---|---|
| radiation | `radiationFlux_Wm2` (F) | `log10(F/F0) / log10(F1/F0)`; `--flux-range F0 F1`, default 1361 to 1e7 W/m^2 (solar constant to about 7000 suns) |
| tidal | `tidal_g` (g) | `log10(g/G0) / log10(G1/G0)`; `--tidal-range G0 G1`, default 0.01 to 10 Earth g |
| thermal | `temperatureK` (T) | `(T - T0) / (T1 - T0)`; `--temp-range T0 T1`, default 330 to 500 K |
| gload | `properAccel_g` | log map over 1 to 100 g |
| speed, thrust | `speedLocal`, `thrust` | Clamped to 0..1 |
| tidal axis | `tidalAxis` | Projected onto the camera's right/up plane; radial when it points within about 11 degrees of the view axis. |
| frame | `job.frame` | Sequence frame index. |

Explicit `--radiation`, `--tidal-ca`, `--tidal-axis`, `--thermal` and `--frame` win over
the metadata. A file without telemetry leaves the stress as given (with a warning); a
file without a JSON header is an error.

### Grading a sequence

```
PostProcessor --sequence <in_dir> <out_dir> [options]
```

Grades every `*.exr` of `in_dir`, in name order, into `out_dir` (created if needed; it
must differ from `in_dir`). Each output keeps the input's file name.

| Option | Default | Meaning |
|---|---|---|
| `--format F` | `png` | What is written per frame: a picture format (`png`, `tiff`, `jxl`, `avif`: the graded picture in `--colorspace`), `exr` (the input carried through with the grade in its header), `both` (`png` and `exr`) or `F+exr` (for example `tiff+exr`). |
| `--first N`, `--last N` | all | Frame range (indices in name order). |
| `--jobs N` | 1 | Frames graded at once on the CPU (1..64); each also uses the thread pool. Ignored with `--gpu`. |
| `--drivers FILE` | none | The per-frame drivers (format below). Without it, every frame's own EXR telemetry is used, at the `job.fps` of the headers (else 24). |
| `--driver-art FILE` | none | Without `--drivers`: values in this drivers file override the telemetry ones per frame (its last frame repeats). |
| `--write-drivers FILE` | none | Save the drivers used, then continue. |
| `--no-motion` | off | No rolling-shutter skew (by default it comes from the previous frame's camera). |

History (peaks, integrals, the lens fracture) is replayed from the first frame, so a
frame graded alone with `--drivers` and `--frame N` equals the same frame of the sequence.
The per-frame flags (`--radiation`, `--tidal-ca`, `--thermal`, `--frame`,
`--radiation-dose`, `--tidal-peak`, `--fracture-axes`, `--motion-prev`, `--png`) are
rejected with `--sequence`; use a drivers file instead.

Drivers file: `{"fps": 24, "frames": [{"radiation": .., "tidal": .., "thermal": ..,
"gload": .., "speed": .., "thrust": .., "axis": radians or "radial"}, ...]}`, or a bare
array of frames. Every key is optional; `tidalCA` is accepted for `tidal`. A frame past
the end of the file uses the last one.

## Effects, drivers and events

Every effect has an **enable** switch, a **max** strength and a **response** to the
per-frame **drivers**: strength = max x response. One-time **events** (the lens
fracture) fire once and their result persists. The model is in
`Source/PostProcessCore/PostEffectTypes.h` and `PostEffects.h`.

**Drivers**: `radiation`, `tidal`, `thermal`, `gload`, `speed`, `thrust`, `time` (seconds
since the first frame) and the constant `one`, each also as `.peak` (running maximum)
and `.int` (time integral; `dose` = `radiation.int`). In a sequence the history is
replayed from the first frame. A frame with no sequence estimates it: peak = value,
integral = 8 s x value.

**Responses**: up to four terms `gain x max(driver - threshold, 0)^exponent`, combined by
sum, max or product. A response with no terms is 0 (the effect stays off). Defaults:
the failure effects follow their own driver (Link follows `thermal`, Dose damage follows
`dose`); every other effect follows `one`, so its strength is its max.

| Effect (JSON key) | Panel row and group | Max is |
|---|---|---|
| `bloom` | Bloom, Optics | bloom intensity |
| `diffraction` | Diffraction spikes, Optics | diffraction strength |
| `lensDust`, `lensSmudge` | Lens dust, Fingerprint smudge, Optics | dust amount, smudge strength |
| `lateralCA`, `vignette` | Lateral CA (px), Vignetting, Optics | |
| `flare`, `ghosts`, `anamorphic` | Lens flare, Ghosts, Anamorphic streak, Lens flare | flare intensity, ghost strength, streak strength |
| `grain`, `sensorNoise` | Film grain, Sensor noise (ISO), Film and sensor | grain strength, ISO gain |
| `tidalOptics` | Tidal optics, Camera failure | tidal CA and optics strength |
| `radiation`, `thermal`, `link` | Radiation, Heat, Link / codec, Camera failure | |
| `doseDamage` | Dose damage, Camera failure | |
| `lensCrack` | Lens crack, Camera failure | crack shear (when: the Lens fracture event) |
| `vhs` | VHS tape (wear), Recording | tape and head wear (see [VHS](VHS.md)) |

**Events**: the lens fracture fires when a driver first passes a threshold (default
`tidal.peak` > 0.90) or at a time; at least "Cracks at once" (`initial`, default 1)
cracks open then, more as the severity driver ("More cracks with", default `tidal.peak`)
passes 0.96, 1.08 and 1.20, up to 4. Each crack keeps the screen tidal axis of the frame
it formed in.

**Drivers in the app**: with timeline telemetry under the camera, the drivers come from
it, replayed from the timeline's first frame exactly as a rendered sequence would be
graded. Otherwise (or with "Manual drivers") the sliders set them. "Values this frame"
shows the current value, peak and integral of each.

## Settings files

`--effects FILE` takes a post settings object, or a file holding one under `post` (a
timeline, `user/settings.json`) or `livePost` (a scenario). Keys missing from the file
keep their defaults.

- Scalars use the field names of `PostProcessSettings`, for example `exposureEV`,
  `gamma`, `bloomEnable`, `bloomIntensity`, `bloomHaloRadius`, `flareEnable`,
  `apertureBlades`, `ghostStrength`, `grainEnable`, `lateralCA`, `vignette`,
  `sensorGain`, `crackShear`, `rsReadout`, the effect switches and maxima
  (`radiationEnable`, `radiationMax`, ...), the VHS keys (see [VHS](VHS.md#settings)),
  and the telemetry mapping (`driverFluxLo`, `driverFluxHi`, `driverTidalLo`,
  `driverTidalHi`, `driverTempLo`, `driverTempHi`, `driverGloadLo`, `driverGloadHi`).
- Choices are integers: `tonemap` (0 none, 1 Reinhard, 2 ACES, 3 AgX), `bloomMode`
  (0 pyramid, 1 lens), `ghostSource` (0 points, 1 image), `glitchStyle` (0 classic,
  1 physical, 2 camera), `crackSite` (0 lens element, 1 cover glass).
- `flareLights`: `[{"uv": [u, v], "color": [r, g, b]}, ...]`.
- `fxResponse`: `{"<effect key>": {"combine": "sum" | "max" | "product", "terms":
  [{"driver": "radiation.peak", "weight": 1, "threshold": 0, "exponent": 1}]}}`.
- `events`: `{"lensFracture": {"enable": true, "trigger": "driver" | "time", "time": 0,
  "driver": "tidal.peak", "threshold": 0.9, "severity": "tidal.peak", "initial": 1}}`.

The camera-failure strengths themselves are per-frame results of the drivers and are
not stored.

## VHS tape

The last stage of the chain records the graded picture to a VHS tape and plays it back,
simulated as analog signals. Enable it with `--vhs W` or the **VHS tape (wear)** row of
the Recording group. See [VHS](VHS.md).

## FlareLab

`FlareLab` is an interactive tool for developing the lens effects without the renderer.
It builds synthetic HDR scenes on the CPU (Point grid, Offscreen sun, Extended disk,
Rocket plume, Multi light, Exposure ramp), grades them with the same CPU grade and shows
the result with an ImGui panel of the tone map, bloom, lens, flare, grain and camera
settings (no camera stress, effect system or VHS). The flare is on by default in the
lab, and "Feed scene's explicit lights to flare" uses the scene's own sources as point
lights. `FLARELAB_SCENE`, `FLARELAB_DUMP` and `FLARELAB_FRAMES` allow a headless capture
(see [Environment variables](Environment-Variables.md#tools)).
