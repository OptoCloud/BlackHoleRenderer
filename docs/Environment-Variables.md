# Environment variables

`BlackHoleRenderer` reads a set of `BHR_*` environment variables at launch. Most are
for scripted runs, A/B tests and debugging; everything they set can also be changed in
the GUI. They are read through `Source/Utils/Env.h`:

- **Flags** are on for any value except an empty string, `0`, `false` or `off`. Where the
  default is on, `0` turns the thing off.
- **Numbers** are clamped to the range given below. A malformed value is ignored and the
  default is kept.
- **Lists** (`W,H` or `a,b,c`; `x` also separates, as in `1920x1080`) are read from the
  left: the values given are set, the rest keep their defaults.

The scene variables are applied to the startup scene. Picking NEW, LOAD or CONTINUE on the
main menu replaces the scene, so for scripted runs combine them with `--no-startup` (or
`BHR_NOSTARTUP=1`) or a headless job (see [Headless rendering](Headless-Rendering.md)).

## Window, size and GPU share

| Variable | Value | Default | Effect |
|---|---|---|---|
| `BHR_SIZE` | `W,H`, 64..7680 x 64..4320 | 1920,1080 | Window size. `--size` sets this variable. |
| `BHR_RENDER_SIZE` | `W,H` or `WxH`, 16..16384 | the window size | Offscreen render size; the window then shows a scaled preview. Takes precedence over a headless job's `--size`; a malformed value is ignored with a warning (the `--size` stays). Ignored in VR. |
| `BHR_BG_DUTY` | 0.05..1 | 0.8 | Share of GPU time a background job in the GUI may use (the GUI slider goes down to 30 %), for this run (not saved). Headless jobs use `--duty` instead (default 1.0). |

## Launch and UI

| Variable | Value | Effect |
|---|---|---|
| `BHR_NOSTARTUP` | flag | Skip the main menu and start in the view (same as `--no-startup`). |
| `BHR_UI` | `startup`, `fly` or `menu` | Force the GUI state at launch: the main menu, the view, or the view with the Adjustments panel open. |
| `BHR_VR` | `1` or `sim` | Start in VR, or with the simulated headset (same as `--vr` / `--vr-sim`). Like those, an error (exit code 2) with a headless job. See [VR](VR.md). |
| `BHR_SHOW_WINDOW` | flag | Headless jobs and `BHR_SHOT` runs show their window (preview and progress) instead of running hidden without taking the focus (same as `--show-window`). |

## Scene and camera

| Variable | Value | Default | Effect |
|---|---|---|---|
| `BHR_SKY` | `texture` or `procedural` | procedural (desktop), texture (VR) | Sky source: `texture` samples the sky cubemap (a loaded sky texture; in VR the baked deprecated procedural sky); anything else means the generated sky, the per-ray physical starfield. See [Sky and starfield](Sky-and-Starfield.md). |
| `BHR_DIST` | 0.01..1e12 (M) | 50 | Camera distance from the hole. |
| `BHR_SSAA` | 1..256 | 16 | Maximum samples per pixel of the full render (the trace uses at most 16). |
| `BHR_MAXSTEPS` | 1..1048576 | 1024 | Maximum geodesic steps per ray of the full render. |
| `BHR_DISKVIEW` | 0..2 | 0 | Disk debug view: 1 false-colours the redshift factor g, 2 turns relativistic shading off. |
| `BHR_DISKIN` | radius in M, or `isco` | 4 | Disk inner edge; never inside the ISCO. |
| `BHR_SUN` | `az,el,diameterDeg` | off | Enable the nearby sun at this direction and size. |
| `BHR_STAR` | `distanceM,azDeg,elDeg,radiusRsun` | off | Enable the companion star. |
| `BHR_OBJECT` | `shape,halfSizeM,distanceM,azDeg,elDeg` | off | Enable the scene object. Shapes: 0 sphere, 1 box, 2 torus, 3 capsule, 4 mesh. |
| `BHR_MESH` | file path | | Import a model as the scene object (place it with `BHR_OBJECT`). |

## Look

| Variable | Value | Default | Effect |
|---|---|---|---|
| `BHR_SKYEV` | -40..10 | -22 | Night-sky exposure in EV. |
| `BHR_DITHER` | 0..2 | the setting (1) | Output dither strength in 8-bit steps, for 8-bit outputs (the 8-bit window swapchain, the VR eyes; "Dither mode" decides when it runs) and `PostProcessor --png`; `0` turns it off (reproducible PNGs and comparisons). Wins over the "Dither" setting for the run. EXR files are never dithered. |
| `BHR_HDR` | `auto`, `sdr`, `sdr8`, `scrgb`, `hdr10` | the setting (`auto`) | Window output mode for the run, see [HDR output](HDR-Output.md). `sdr8` is the historical 8-bit swapchain. Scripted runs always use 8-bit. |
| `BHR_PAPER_WHITE` | 1..1000 nits | the setting (0 = Windows SDR white, else 80) | Brightness of picture white in HDR output. |
| `BHR_PEAK_NITS` | 1..10000 nits | the setting (0 = the monitor's report) | Peak luminance for the HDR10 metadata. |
| `BHR_WINDOWED` | `1` | off | Interactive sessions start as the window was left (borderless full screen the first time); this starts windowed for this run (F11 toggles either way). |
| `BHR_FPS_CAP` | 0..1000 | 60 | Live frame limit of the interactive window in frames per second (0 = no limit), for this run (not saved). The Options page sets the same value and saves it (`pacing.fpsCap`); a value that is not a preset shows as "Custom (N fps)". Zero also disables adaptive pacing for distant sky views (`pacing.paceFarSky`). Headless jobs and VR are never limited by it. |
| `BHR_NO_NEAR_STARS` | `1` | off | Turns off the generated stars within 30 pc of the camera; only the hashed starfield is drawn. |
| `BHR_NEAR_DEBUG` | `1` | off | Logs one line about the generated near stars (camera position, count, nearest star). |
| `BHR_DISKTEMP` | 100..1e9 K | 4700 | Disk peak temperature. |
| `BHR_DISKSCAT` | 0..1 | 0 | Disk electron scattering (0 = purely absorbing). |
| `BHR_DISKH` | 0..0.3 | 0.05 | Volumetric disk thickness, scale height over radius (0 = thin sheet). |
| `BHR_RINGGAIN` | 1..12 | 1 | Photon ring gain. |

## Capture and debugging

| Variable | Value | Effect |
|---|---|---|
| `BHR_SHOT` | frame number | Run without a person, wait for the full render from that frame on, write `auto_shot.exr` and exit. The window stays hidden unless `BHR_SHOW_WINDOW=1`. |
| `BHR_SHOT_RAW` | flag | With `BHR_SHOT`: also write `auto_shot_raw.exr` with the data part and metadata. |
| `BHR_SHOT_PICTURE` | flag | With `BHR_SHOT`: also write `auto_shot.png`, the display picture of what is shown (16-bit sRGB PNG). |
| `BHR_SHOT_PREVIEW` | flag | With `BHR_SHOT`: capture the progressive preview instead. |
| `BHR_TRACE_MAX_UNITS` | 0..65536 | Cap the full render's trace units per frame; below 1 means no cap. |
| `BHR_TRACE_BATCH` | flag | Log the full render's batches. |
| `BHR_PREVIEW_FP64` | flag | Trace the progressive preview in fp64 instead of fp32. |
| `BHR_FAR_LOG` | flag | Log the far-field point source measurement. |

Details of the capture helpers are in [Headless rendering](Headless-Rendering.md#capture-helpers-bhr_shot).

## VR

Read only when VR is active, except `BHR_VR_POST`. A value given here beats the one
saved in `user/settings.json` for this run only: it is never written to the file (moving
the matching control in the app saves the new value as usual). See [VR](VR.md) for what
these mean.

| Variable | Value | Effect |
|---|---|---|
| `BHR_VR_POST` | flag | Post FX on (or off with `0`). Outside VR the same switch sets the live post FX of the desktop preview. |
| `BHR_VR_FPS` | 24..240 | Target frame rate. |
| `BHR_VR_STEPS` | 8..192 | Max geodesic steps. |
| `BHR_VR_WEAKFIELD` | -1, 0..1e6 (M) | Analytic far-field radius; -1 = automatic from the pixel size, 0 = integrate every ray. |
| `BHR_VR_SCALE` | 0.01..100 | World scale, M per metre. |
| `BHR_VR_FP64` | flag | Trace the eyes in fp64. |
| `BHR_VR_BUDGET` | min budget..1 | Pin the governor's budget (governor off, resolution level held); the floor is the level's scale squared times the lowest density. |
| `BHR_VR_LOG` | flag | Log governor stats every 2 s. |
| `BHR_VR_SHOT` | frame number | Write `vr_left.exr` and `vr_right.exr` at that frame and exit. |
| `BHR_VR_SIM_EYE` | 256..4096 | Simulated headset: square eyes of this size. |
| `BHR_VR_HIDDEN_AREA` | flag or `flip` | Hidden-area mask (default on): pixels the lenses never show are drawn black and not traced. `0` off; `flip` mirrors the mesh vertically. |
| `BHR_VR_SIM_HIDDEN` | flag | Simulated headset: give it a stand-in hidden-area mesh (an ellipse and a nose cut-out). |
| `BHR_VR_PANEL_TEST` | flag | Draw the in-headset panel on the simulated headset too. |

## Tests

Read by `BlackHoleTests` (see [Testing](Testing.md)).

| Variable | Value | Effect |
|---|---|---|
| `BHR_TEST_GPU` | substring of a device name | Pick the GPU for the GPU suites (for example `llvmpipe`, a software Vulkan device). |
| `BHR_VHS_DIAG` | set | Print the measured numbers of the `Vhs` suite. |
| `BHR_ATMO_V12` | set | Run `AtmoReduction.ThreeBinErrorPerPreset` (the three-bin atmosphere error against the 40-bin reference, many minutes on the CPU); skipped otherwise. |

## Tools

These are read by the separate tools, not by the renderer.

| Variable | Tool | Effect |
|---|---|---|
| `BHR_GPU` | PostProcessor | With `--gpu`: pick the device by a substring of its name (falls back to `BHR_TEST_GPU`). |
| `SKYPREVIEW_SUN` | SkyPreview | `azDeg,elDeg,diameterDeg[,tempK]`: add the nearby sun. |
| `FLARELAB_SCENE` | FlareLab | Starting scene, by index. |
| `FLARELAB_DUMP` | FlareLab | Write the graded scene to this PNG path. |
| `FLARELAB_FRAMES` | FlareLab | Run this many frames, then exit. |

ParticleLab reads its own `PARTICLELAB_*` variables; see `Source/ParticleLab/ParticleLab.cpp`.

## Build options

`BHR_NO_DEBUG_LAYERS` is a CMake option, not an environment variable: configure with
`-DBHR_NO_DEBUG_LAYERS=ON` to leave the debug data layers out of the EXR output. See
[Building](Building.md#build-options).
