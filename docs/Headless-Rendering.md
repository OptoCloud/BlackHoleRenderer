# Headless rendering

`BlackHoleRenderer` can render a still or a whole timeline without the GUI. No window is
shown and the focus is left where it was (the window exists hidden, only so Vulkan has a
surface; the job traces without presenting), input is ignored, and the app exits when the
job is done. `--show-window` (or `BHR_SHOW_WINDOW=1`) brings back the visible window with a
small preview and a progress overlay. The `BHR_SHOT` auto-capture runs hidden the same way. Run it from the bin directory (see
[Building](Building.md)).

```
BlackHoleRenderer --render-still out.exr [--timeline t.json --time s] [options]
BlackHoleRenderer --render-sequence t.json --out dir [--name prefix] [options]
options: --size WxH  --duty 0.05..1  --budget ms  --draft  --show-window
```

`BlackHoleRenderer --help` lists every option with its description and default.

## Examples

```
cd build/bin/Release        # build/bin with a single-config generator

# A 4K final still of the startup view
BlackHoleRenderer --render-still renders/default_4k.exr --size 3840x2160

# A draft still posed from a timeline at t = 2.5 s, using half the GPU
BlackHoleRenderer --render-still renders/t2_5.exr --timeline timeline.json --time 2.5 --draft --duty 0.5

# Every frame of a timeline
BlackHoleRenderer --render-sequence timeline.json --out frames/flyby --name flyby --size 1920x1080

# Grade a still to PNG (see "Turning an EXR into a PNG" below)
PostProcessor renders/default_4k.exr renders/default_4k_graded.exr --png renders/default_4k.png
```

## Options

| Option | Default | Meaning |
|---|---|---|
| `--render-still <out.exr>` | | Trace one final image and write it to `out.exr` (parent folders are created). |
| `--timeline <file>` `--time <s>` | time 0 | Still only: take the camera pose (and the animated parameters, unless the timeline is camera-only) from the timeline at time `s`. |
| `--render-sequence <timeline.json>` | | Render every frame of the timeline. |
| `--out <dir>` | `frames` | Sequence output folder (created if missing). Ignored for stills. |
| `--name <prefix>` | `frame` | Sequence file prefix: files are `<dir>/<prefix>_00000.exr`, `_00001.exr`, ... |
| `--size WxH` (or `W,H`) | the window size | Offscreen render size, 16..16384 per side. It may exceed the monitor: the window (when shown) is only a preview, fitted inside 1280 x 720 with the same aspect ratio. |
| `--duty <0.05..1>` | 1.0 | Share of GPU time the job may use; the rest of each frame the GPU is left idle. Values outside the range are clamped to it. |
| `--budget <ms>` | 400 | GPU time per submission, clamped to 4..1000. Lower it if the GPU is reset (Windows resets a submission that runs longer than about 2 s). |
| `--draft` | off | Draft quality: fp64, 1 ray per pixel. Default is Final (fp64, supersampled on edges). |
| `--show-window` | off | Show the window (preview and progress overlay) instead of running hidden. Same as `BHR_SHOW_WINDOW=1`. |

`--vr` and `--vr-sim` cannot be combined with a headless job, `--render-still` not with
`--render-sequence`, and `--timeline` (a still's pose) not with `--render-sequence`. An
unknown argument, a missing value or a malformed one (`--time soon`, `--size big`) prints
the error and exits with code 2.

Without `--size` the render size is the window size (1920 x 1080 unless `BHR_SIZE` says
otherwise). `BHR_RENDER_SIZE`, if set, takes precedence over both.

## What is rendered

- A headless run skips the main menu and does **not** read `user/settings.json`. The
  scene is the startup view: the default parameters (spin a = 0.9 M, volumetric disk,
  procedural sky) and an orbit camera at 50 M, elevation 0.3 rad. `BHR_*` scene
  variables (for example `BHR_SKY`, `BHR_DIST`, `BHR_SUN`, `BHR_DISKH`) still apply; see
  [Environment variables](Environment-Variables.md).
- With a timeline, the pose comes from it; see [Timeline](Timeline.md). A sequence has
  `floor(duration * fps) + 1` frames; frame `n` is posed at `n / fps` seconds.
- Headless sequences **resume**: frames whose file already exists are skipped. Delete
  the folder (or the frames) to render them again.

## Exit codes

| Code | Meaning |
|---|---|
| 0 | The job finished and every file was written. |
| 2 | Bad arguments, the timeline could not be loaded, a sequence timeline has no keys, or a file could not be written (for example after a GPU device loss). |
| 1 | Fatal error, for example shaders not found because the working directory is not the bin directory. |

## Scheduling and calibration

The full render is traced in units of 8 rows, a batch of them per submission, packed up
to the budget from a learned cost per unit. The learned costs are stored in
`calibration.json` in the working directory, keyed by GPU, render size, samples, max
steps and step size, so the next job of the same kind starts with full-size
submissions. Delete the file to measure again.

## EXR output

Stills and sequence frames are one multi-layer OpenEXR file each:

| Channels | Type | Content |
|---|---|---|
| `R G B A` | half | Linear beauty (scene-referred, no tone map). |
| `post.R post.G post.B post.A` | half | Only from render mode in the GUI, when the CPU grade is on and current. Never written by headless jobs. |
| `hitMask.Y` | uint32 | What the ray hit (data layer). |
| `stepCount.Y` | uint32 | Integrator steps used. |
| `closestR.Y` | float32 | Closest approach to the hole along the ray. |
| `ssaaCount.Y` | uint32 | Rays traced for the pixel. |
| `escapeDir.R G B A` | half | Direction the ray left in. |

The data layers are absent in builds configured with `BHR_NO_DEBUG_LAYERS=ON`.

The EXR `comments` header attribute holds a JSON block:

- `renderer`, `exposureEV`, `bloom`
- `blackHole`: mass, spin, spinPerMass, influenceMul, influenceRadius, stepSize,
  maxSteps, ssaa, disk settings, photonRingGain, cameraHover, cameraVelocityBlend,
  cameraVelocityApplied, horizon, isco
- `camera`: position, forward, orientation (quaternion), basisForward / basisRight /
  basisUp, fovY (radians), fovYDeg
- `telemetry` and `subject`: only when the timeline carries them (see [Timeline](Timeline.md))
- `job`: kind, quality, tracedSsaa, traceSeconds, gpu; for sequences also frame,
  frameCount, time, fps

## Turning an EXR into a PNG

Use the PostProcessor CLI (see [Post-processing](Post-Processing.md)). It never modifies
its input:

```
PostProcessor render.exr render_graded.exr --png render.png
PostProcessor render.exr render_flat.exr --png render_flat.png --tonemap none --no-bloom
```

## Capture helpers (`BHR_SHOT`)

These run the interactive app without a person (no main menu, input ignored, no user
settings) and exit after one capture:

| Variable | Effect |
|---|---|
| `BHR_SHOT=<frame>` | Switch to the full render, wait for it to finish (from that frame on; gives up 20000 frames later), write `auto_shot.exr` and exit. The file is the full render's linear beauty (RGBA half, before bloom and tone map, the same as the `R G B A` layer above) without metadata; with `BHR_SHOT_PREVIEW` it is the preview's linear image. |
| `BHR_SHOT_RAW=1` | With `BHR_SHOT`: also write `auto_shot_raw.exr`, the multi-layer EXR with metadata described above. |
| `BHR_SHOT_PREVIEW=1` | With `BHR_SHOT`: capture the progressive preview at that frame instead of the full render. With `--timeline f --time s` the camera is posed from that timeline. |

`BHR_TRACE_MAX_UNITS` and `BHR_TRACE_BATCH` cap and log the full render's scheduling; see
[Environment variables](Environment-Variables.md#capture-and-debugging).

## Comparing renders

Final renders are not bit-reproducible from run to run: a few whole trace units can
differ by about 1e-4 relative. An 8-bit PNG comparison hides this and reports the images
as identical. Compare the EXR channels instead (for example with Python's OpenEXR
bindings); `closestR.Y` is the most sensitive layer. Compare against more than one
baseline run before calling a difference real.
