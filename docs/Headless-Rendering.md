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
| `--single-part` | off | Write the EXR as one flat part (`R G B` plus `data.closestR.Z`, `data.hit.id`, ...) for tools that cannot read multi-part files. |
| `--data-layers <none\|standard\|observer>` | `standard` | The EXR's data part: `none` writes the beauty only, `observer` adds the observer-frame arrival direction (`obsDir.X .Y .Z`). |
| `--format <png\|tiff\|jxl\|avif>` | none | Also write the display picture beside each EXR, same name, this format's extension: the full render's composite (exposure, bloom, Reinhard tone map). `avif` only in an AVIF build. |
| `--colorspace <name>` | `srgb` | The picture's colour space: `srgb`, `display-p3`, `lin-rec709`, `lin-rec2020`, `rec2020-pq`, `rec2020-hlg`, `scrgb` (TIFF and JPEG XL only). Alone it implies `--format png`. A combination the format cannot tag (PQ or HLG in TIFF, scRGB in PNG or AVIF) is an error. |
| `--paper-white <nits>` | 203 | For the HDR spaces: nits of picture white (10..1000). |
| `--peak <nits>` | 1000 | For the HDR spaces: the peak (80..10000, at least the paper white); the composite rolls its highlights off to peak / paper white. |
| `--show-window` | off | Show the window (preview and progress overlay) instead of running hidden. Same as `BHR_SHOW_WINDOW=1`. |

`--vr`, `--vr-sim` and `BHR_VR` cannot be combined with a headless job, `--render-still` not with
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

Stills and sequence frames are one multi-part OpenEXR file each, and nothing else unless
`--format` / `--colorspace` asks for a display picture beside it: part `beauty` (scene-linear `R G B` half, no alpha, before exposure, bloom and tone
mapping) and part `data` (float32 layers `closestR.Z`, `escapeDir.X .Y .Z`, `hit.id`,
`hit.maxed`, `samples.count`, `steps.count`). Part 0 carries the metadata as a JSON block in
`comments` and as typed `bhr:` attributes: the scenario (`params`, `blackHole`), the camera
pose and basis, the observer's 4-velocity and speed, the forces, the ship in flight mode,
the time and the job (kind, quality, GPU, frame). [Image export](Image-Export.md) defines
every layer, value and metadata block. `--single-part` and `--data-layers` change the
layout; builds configured with `BHR_NO_DEBUG_LAYERS=ON` write the beauty only.

## Turning an EXR into a PNG

Use the PostProcessor CLI (see [Post-processing](Post-Processing.md)). It never modifies
its input:

```
PostProcessor render.exr render.png
PostProcessor render.exr render_graded.exr --picture render.tif --colorspace display-p3
PostProcessor render.exr render_flat.png --tonemap none --no-bloom
```

Or let the render write the plain composite next to the EXR:
`BlackHoleRenderer --render-still out.exr --format png` (also `out.png`).

## Capture helpers (`BHR_SHOT`)

These run the interactive app without a person (no main menu, input ignored, no user
settings) and exit after one capture:

| Variable | Effect |
|---|---|
| `BHR_SHOT=<frame>` | Switch to the full render, wait for it to finish (from that frame on; gives up 20000 frames later), write `auto_shot.exr` and exit. The file is the full render's scene-linear beauty (the `beauty` part above, with the metadata, no data part); with `BHR_SHOT_PREVIEW` it is the preview's linear image. |
| `BHR_SHOT_RAW=1` | With `BHR_SHOT`: also write `auto_shot_raw.exr`, the full EXR (beauty and data parts) described above. |
| `BHR_SHOT_PICTURE=1` | With `BHR_SHOT`: also write `auto_shot.png`, the display picture F12 would write with the default settings (16-bit sRGB PNG of the picture on screen). |
| `BHR_SHOT_PREVIEW=1` | With `BHR_SHOT`: capture the progressive preview at that frame instead of the full render. With `--timeline f --time s` the camera is posed from that timeline. |

`BHR_TRACE_MAX_UNITS` and `BHR_TRACE_BATCH` cap and log the full render's scheduling; see
[Environment variables](Environment-Variables.md#capture-and-debugging).

## Comparing renders

Final renders are not bit-reproducible from run to run: a few whole trace units can
differ by about 1e-4 relative. An 8-bit PNG comparison hides this and reports the images
as identical. Compare the EXR channels instead (for example with Python's OpenEXR
bindings); `closestR.Z` is the most sensitive layer. Compare against more than one
baseline run before calling a difference real.
