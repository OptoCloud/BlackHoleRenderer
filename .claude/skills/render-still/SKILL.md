---
name: render-still
description: Render a final-quality still or a timeline sequence of the renderer headless (--render-still / --render-sequence), optionally from a hand-written timeline JSON, and turn the EXR into a PNG with PostProcessor. Use to check or time a render change, compare renders, or produce an image without touching the GUI.
---

# Headless still or sequence

Never start a render while another long render runs (GPU contention, TDR). Never drive the GUI with
synthetic input; headless jobs are the way to see results.

## Run

From the bin dir (shaders load relative to the working directory), for example
`<repo>/build/bin/Release`:

```
BlackHoleRenderer --render-still out.exr --size 1920x1080
BlackHoleRenderer --render-still out.exr --timeline shot.json --time 0 --size 3840x2160
BlackHoleRenderer --render-sequence shot.json --out frames --name frame
```

- Without `--timeline` the still uses the startup view.
- Options: `--size WxH` (offscreen, may exceed the monitor), `--draft` (fp64, 1 ray per
  pixel, fast), `--duty 0.05..1` (GPU share, headless default 1), `--budget ms` (GPU time per
  submission, default 400).
- Sequence frames are `<out>/<name>_NNNNN.exr`; frames that already exist are skipped, so a
  rerun resumes.
- Exit code: 0 done, 2 failed (bad arguments, timeline load failure, failed job), 1 fatal
  exception. No window is shown and the focus is not taken (the job runs hidden);
  `--show-window` (or `BHR_SHOW_WINDOW=1`) shows the progress window instead.
- `calibration.json` beside the exe caches the scheduler's ms per trace unit; delete it to
  re-measure. `BHR_TRACE_MAX_UNITS=1` reproduces the old one-batch-per-frame schedule.

## Minimal timeline JSON

Schema (`Source/App/Timeline.h`): `{version, fps, smooth, animateParams, keys:[{t, pos,
yaw, pitch, roll, fovY, params, telemetry?}], subject?}`. Positions are in units of M
(world frame, hole at the origin by default, spin along +Z). Angles are radians: yaw about +Z from +X,
pitch above the XY plane, `fovY` vertical. `params` holds `BlackHoleParams` fields by name
(see the field table in `Source/App/Timeline.cpp`); missing fields keep the app's current
values. A one-key timeline is a fixed camera.

```json
{"version": 1, "fps": 30, "smooth": true, "animateParams": true,
 "keys": [{"t": 0, "pos": [33.0, -8.0, 5.6], "yaw": 3.12, "pitch": -0.115, "roll": 0.0,
           "fovY": 0.80, "params": {"spin": 0.9, "diskEnabled": true}}]}
```

`Tests/shadow_check.py` is a worked example that writes such a file and runs the still.

## EXR to PNG

```
PostProcessor out.exr out.png                               # 16-bit sRGB PNG, tagged
PostProcessor out.exr graded.exr --picture out.tif --colorspace display-p3 --tonemap none --no-bloom
```

Or ask the render for its plain composite beside the EXR: `--render-still out.exr --format png`
(`--colorspace`, `--paper-white`, `--peak` for HDR pictures). Without them a render writes the
EXR only.

Output must differ from input; the input is never modified. Default tonemap is `aces`.
`PostProcessor --help` lists all lens and camera options.

## Comparing renders

Final renders are not bit-reproducible run to run: a few whole 64x8 trace units differ by
about 1e-4 relative. 8-bit PNG diffs hide this, so a zero PNG diff proves nothing. Compare
EXR channels (python `OpenEXR`; `closestR.Z` in the `data` part is the most sensitive) against several baseline
runs and treat unit-shaped 1e-4 differences as noise.

## Alternative: BHR_SHOT

`BHR_SHOT=<frame>` captures `auto_shot.exr` once the full render at that frame is complete,
then exits. `BHR_SHOT_PREVIEW=1` captures the progressive preview instead;
`BHR_SHOT_RAW=1` also writes `auto_shot_raw.exr` with metadata. Prefer `--render-still`:
its pose does not depend on a frame count.
