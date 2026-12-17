# Running

## Launching

Start `BlackHoleRenderer` from its bin directory (see [Building](Building.md)); shaders,
settings and outputs are all relative to the working directory.

```
BlackHoleRenderer [--vr | --vr-sim] [--no-startup] [--size WxH]
BlackHoleRenderer --render-still out.exr [--timeline t.json --time s] [options]
BlackHoleRenderer --render-sequence t.json --out dir [--name prefix] [options]
BlackHoleRenderer --display-info
```

| Switch | Effect |
|---|---|
| `--no-startup` | Skip the main menu and go straight to the view. Same as `BHR_NOSTARTUP=1`. Use it for scripted runs. |
| `--size WxH` | Window size (also accepts `W,H`). Clamped to 64..7680 x 64..4320. The default window is 1920 x 1080. For headless jobs it is the offscreen render size instead. |
| `--vr` | Render to a SteamVR headset; falls back to the desktop when there is none. See [VR](VR.md). |
| `--vr-sim` | Simulated headset, for development only. |
| `--render-still`, `--render-sequence` | Headless jobs. See [Headless rendering](Headless-Rendering.md). |
| `--display-info` | Print what the OS reports about each monitor (HDR on or off, colour space, peak / full-frame / min nits, SDR white level, bits per colour, advanced colour) and exit 0. Opens no window and starts no Vulkan. Cannot be combined with a job or VR. See [HDR output](HDR-Output.md). |
| `--help`, `-h` | List every option with its description and default, then exit. The list is generated from the parser, so it is always current. |
| `--version` | Print the version and exit. |

`--vr` and `--vr-sim` exclude each other. A repeated option keeps its last value.

Exit codes: 0 success, 2 bad arguments (an unknown option, a missing or malformed value,
options that exclude each other) or a failed headless job, 1 a fatal error (for example a
missing shader file).

The log goes to the console and to `blackhole.log` in the working directory (rewritten
on every start; `--help`, `--version`, `--display-info` and a rejected command line leave
it alone).

## Main menu

Without `--no-startup` the app opens on a main menu. Nothing is traced while it shows;
the background is a still image (`Assets/Menu/menu_bg.png`).

| Item | What it does |
|---|---|
| CONTINUE | Only when a last session exists: resume it. |
| NEW | Pick a preset and press Start. Presets: Kerr with plasma disk (the default view), Schwarzschild, Near-extremal Kerr, Thick scattering disk, Thin sheet disk, Edge-on, Lensing only. |
| LOAD | The last session, recent scenario files, or a scenario `.json` by path or file dialog. |
| OPTIONS | Window size or borderless full screen, preview quality, procedural sky on or off, GPU share and chunk budgets, overlays (corner HUD, cockpit, frame graphs). |
| CONTROLS | The key binding editor. |
| RENDER JOB | Render the selected scenario in the background as a still or as a timeline sequence, with progress and ETA. Choose quality, GPU share and render size (window size up to 7680 x 4320, or a custom size up to 16384). |
| VIRTUAL REALITY | Restart the renderer in SteamVR mode (same as `--vr`). |
| QUIT | Close the app. |

**Options > Reduce GPU load in distant views** is on by default
(`pacing.paceFarSky`). When the desktop preview switches to the sky alone, the
renderer measures GPU time and aims to spend half the frame on the sky. A 14 ms
sky pass gives a 28 ms frame (about 36 fps) at a 60 fps limit. Each frame still
uses the current camera at full resolution. The extra wait never targets less
than 30 fps, and a lower frame limit still wins. Turn the option off for a faster
preview. Setting Frame limit to Off also disables it. VR and render jobs are unaffected.

## In the renderer

The view is the realtime preview. Two panels slide in over it:

- **Pause menu** (Escape, from the left). Rendering and flight are on hold. Buttons:
  Resume, Adjustments, Render mode, Save, Save as..., Scenario files, Presets,
  Key bindings, Overlays, Exit to main menu (Exit VR inside VR), Exit to desktop.
- **Adjustments** (Tab, from the right). One page at a time, chosen by buttons along the
  top: Renderer, Flight, Camera, Black Hole, Disk, Objects, Sky, Post FX, Timeline,
  Stats, and VR (only in VR). A search box ("Search settings ...") lists every group that
  matches the typed words instead. While Adjustments is open, a timeline dock (play,
  stop, add key, append key, loop, scrubber) sits along the bottom and a status bar
  shows the render state, distance to the hole, spin, render size and frame rate.

Overlays:

- **Corner HUD**: render state, frame rate, position and attitude. Shown in flight mode
  only.
- **Cockpit** (H): reticle, pitch ladder, altitude and speed tapes, heading strip,
  prograde and retrograde markers. Flight mode only. See [Flight mode](Flight-Mode.md).
- **Frame graphs** (F3): frame time, GPU trace time per frame, per-pass GPU timings.
- While a full render traces, a progress readout with ETA is shown instead.

### Camera

- **Orbit**: left drag rotates, right drag pans, the wheel zooms.
- **Free-fly**: the cursor is captured and the mouse looks; W A S D move, Space and
  Left Ctrl go up and down, Q and E roll, Left Shift moves faster, the wheel changes the
  fly speed. Once the camera has been rolled it turns about its own axes; V levels the
  horizon.
- F switches to free-fly, O back to orbit.

### Key bindings

| Action | Default key |
|---|---|
| Menu / back | Escape |
| Adjustments panel | Tab |
| Render mode | R |
| Quick render of the view | T |
| Screenshot (what is on screen) | F12 |
| Lock camera and scene | L |
| Cockpit overlay | H |
| Frame graphs | F3 |
| Toggle full screen | F11 |
| Camera: free-fly / orbit | F / O |
| Fly forward / back / left / right | W / S / A / D |
| Fly up / down | Space / Left Ctrl |
| Roll left / right | Q / E |
| Extra speed (hold) | Left Shift |
| Flight mode (thrusters) | G |
| Flight: brake (hold) | X |
| Level the horizon | V |
| Flight: stabilised RCS on / off | Z |
| HUD reference: disk / hole | B |

Every action can be rebound: main menu, CONTROLS, or pause menu, Key bindings. Click an
action's key, then press the new one (Escape cancels, except when rebinding Menu
itself). A key used by two actions is shown in the warning colour. "Reset to defaults"
restores the table above. Bindings are saved to `user/keybinds.json`; mouse buttons and
the wheel cannot be bound.

## Render modes

| Mode | How to get it | What it is |
|---|---|---|
| Realtime preview | default | Progressive fp32 trace that refines to one ray per pixel. With "Stop tracing once the preview has settled" (on by default) the GPU rests once the picture is complete and nothing changes. |
| Quick render | T, or Renderer page | Traces the current view in place at the "Quick quality" (Draft by default). Nothing is locked: moving the camera or changing a setting returns to the preview. Press T again to go back. |
| Idle refine | Renderer page, opt-in | Starts a quick render by itself after the view has rested for the "Rest time" (0.2..60 s, default 2 s). |
| Render mode | R, or the pause menu | A three-step panel: 1 Set up, 2 Render, 3 Post-process. Camera and scene controls are locked until you exit (Escape). |
| Sky only | automatic | Far enough away that the hole and everything near it is below a pixel, only the sky is drawn; further still the preview tracer is unloaded. Toggle: Renderer page, "Drop the hole when it no longer changes the picture". Not used with the physical starfield. |

Full-render quality is **Draft** (fp64, 1 ray per pixel) or **Final** (fp64,
supersampled on detected edges up to "Sub-pixel samples", 1..16, default 16; flat
regions use 4).

Render mode steps:

1. **Set up**: render size (window size or an offscreen size up to 16384), quality,
   sub-pixel samples, step size, max steps (256..16384), influence radius, analytic
   shadow, chunk budget.
2. **Render**: progress, elapsed time, ETA, Cancel.
3. **Post-process**: view the beauty or a data layer (Hit mask, Step count, Closest
   approach, SSAA samples, Escape direction), set exposure and bloom of the display
   composite, grade with the CPU post-process panel, and **Save EXR** (default
   `renders/<YYYYMMDD_HHMMSS>.exr`). See [Post-processing](Post-Processing.md).
   The exposure is also the live preview's (and the VR eyes') when post FX are off: the
   preview is shown through the same exposure and Reinhard curve as the full render,
   without the bloom, so switching between the two does not change the brightness.
   **Dither** (here and in the Renderer group, Display section; default 1, 0 = off):
   see [Output dither](#output-dither).

### Output format

The window uses the deepest output the monitor and the driver offer: HDR (scRGB fp16 or
HDR10) when Windows HDR is on for its monitor, else a 10-bit or fp16 sRGB swapchain, and
the 8-bit `B8G8R8A8_SRGB` swapchain only when nothing deeper is listed. A deeper swapchain
removes the banding of smooth dark gradients. The Renderer group's Display section picks
the mode (Output: auto, SDR, SDR 8-bit, HDR scRGB, HDR10), sets paper white, peak and UI
white for HDR and shows the detected monitor and the reason for the mode; the stats overlay
shows the output. While VR is on the window uses 8-bit. Scripted and headless runs always
use 8-bit and never query the monitor; EXR files do not depend on any of this. Details,
the settings keys and a check list: [HDR output](HDR-Output.md).

### Output dither

Rounding a smooth dark gradient to 8 bits shows steps (banding), most of all on OLED
panels. Every picture on an 8-bit output (the 8-bit swapchain, the VR eyes) gets
triangular noise of "Dither" 8-bit steps (0..2, default 1) added before that rounding, in
the encoded sRGB space, so the steps become a fine grain with the same average brightness.
The pattern changes only when the picture does: a settled preview or a finished render
keeps a still grain. "Dither mode" (default auto) runs it only on 8-bit outputs; "Always"
also dithers a deeper swapchain (in 8-bit steps), "Off" never. Saved EXR files and
screenshots are never dithered; `PostProcessor --png` dithers its 8-bit PNG the same way.
Saved in `user/settings.json` (`display.dither`, `display.ditherMode`); `BHR_DITHER`
overrides the strength.

### Render lock

L toggles a lock on the camera and the scene (the full render restarts on any camera
move or parameter change otherwise). The lock is also on automatically during render
jobs and in render mode; the status bar shows "LOCKED" and the reason. While locked the
window cannot be resized.

### Background jobs

Started from the main menu (RENDER JOB) or from the Timeline page ("Render sequence
(background)"). A "Rendering" window shows progress, ETA, throughput and a Cancel
button. GPU budget settings (Renderer page, or OPTIONS on the main menu):

| Setting | Default | GUI range | Meaning |
|---|---|---|---|
| GPU share | 80 % | 30..100 % | The job leaves the GPU idle for the rest of the time. `BHR_BG_DUTY` (0.05..1) overrides it at launch. |
| Job chunk budget | 150 ms | 20..1000 ms | GPU time per submission during a background job. |
| Render chunk budget | 50 ms | 8..250 ms | GPU time per frame while render mode or a quick render traces. |

Windows resets a GPU whose single submission runs longer than about 2 s (TDR); the
budgets are capped well below that.

## Screenshots and saved files

| File | Written by | Content |
|---|---|---|
| `screenshots/<stamp>_view.png` (or `.tif`, `.jxl`, `.avif`) | F12 or the Screenshot button | The picture on screen now, display-referred (exposure, tone map, bloom, the post FX or the CPU grade when they are shown), as a tagged display file: by default a 16-bit sRGB PNG; on an HDR output a Rec.2020 PQ picture at the display's paper white and peak. Format and colour space: Renderer page, Screenshot picture. |
| `screenshots/<stamp>_view.exr` | F12 or the Screenshot button, next to the picture | The scene-linear source of what is on screen now: the preview's linear image (post FX are not applied), or the full render's HDR image as far as it has got (before bloom, tone map and the CPU grade, also in a debug view). One beauty part, half-float R G B, with the metadata ([Image export](Image-Export.md)). |
| `renders/<stamp>.exr` (or your path) | Render mode Save EXR, RENDER JOB still | Multi-part EXR: scene-linear beauty, data part, metadata; never the grade. See [Image export](Image-Export.md). |
| `renders/<stamp>.png` (or the chosen format) | Render mode Save picture | The finished render as shown (its composite, or the grade when it is on) in the format and colour space chosen under the Save buttons. |
| `<folder>/<prefix>_NNNNN.exr` | Sequence jobs | One multi-layer EXR per frame (GUI defaults: folder `frames`, prefix `shot`). |

The screenshot key and button are not available during jobs or in VR.

The display picture's settings (Renderer page, "Screenshot picture", and render mode under
Save): format (PNG 16-bit, TIFF, JPEG XL, AVIF in an AVIF build), colour space (sRGB,
Display P3, linear Rec.709 / Rec.2020, Rec.2020 PQ, Rec.2020 HLG, scRGB; a choice the format
cannot tag is greyed out), paper white (10..1000 nits, default 203) and peak (80..10000 nits,
default 1000, at least the paper white) for the HDR spaces, and "HDR display: Rec.2020 PQ at
its levels" (on: F12 on an HDR output writes PQ at the display's paper white and peak
instead). They are saved under `export` in `user/settings.json`. Details of each format and
tag: [Image export](Image-Export.md#display-pictures).

## Settings and session files

All in the working directory:

| File | Content |
|---|---|
| `user/settings.json` | User settings: flight model settings, HUD toggles and the last Adjustments page, distance and speed units, VR governor floors and targets, world scale and panel dimensions, distance-tier settings, preview steps and idle refine, output dither, GPU share and budgets, look sensitivity and roll rate, window mode and windowed size (`window.fullscreen`, `window.width`, `window.height`; borderless full screen the first time), frame limit (`pacing.fpsCap`), live post FX, display output mode, paper white, peak, UI white and dither mode, the display picture's export settings (`export.format`, `export.colorSpace`, `export.paperWhite`, `export.peakNits`, `export.hdrFollowsDisplay`). Missing or invalid values keep their defaults; numbers are clamped. The file has a `version` key; keys this version does not know are kept when it saves. A file that is not valid JSON is renamed to `settings.json.bad` (not overwritten) and the defaults are used. Launch-time environment overrides (`BHR_VR_*`, `BHR_BG_DUTY`, `BHR_FPS_CAP`, `BHR_WINDOWED`, `--size`) are never saved. |
| `user/keybinds.json` | Key bindings, by action name. Saves replace the file atomically. |
| `user/last_session.json` | The scenario at the moment you left an interactive desktop session (not written by headless or VR runs, or when quitting from the main menu). CONTINUE loads it. |
| `user/recent.json` | The last 8 scenario files used. |
| `calibration.json` | The full-render scheduler's learned cost per trace unit, per GPU, size, samples and step settings. Delete it to make the next job measure again. |

Scripted runs (headless jobs, `BHR_SHOT`) neither read nor write `user/settings.json`.

## Scenarios

A scenario is one JSON file with the black hole, disk, sky, object and render settings,
the camera pose and the live post FX. Save it from the pause menu (Save, Save as...,
or Scenario files), load it from the main menu (LOAD) or the pause menu (Scenario
files). Top-level keys:

| Key | Content |
|---|---|
| `scenario`, `name` | Format version (2; v1.0.0 wrote 1, both load the same) and the file's stem. |
| `camera` | `pos` [x,y,z], `yaw`, `pitch`, `roll`, `fovY` (radians), `mode` (`orbit` or `freefly`), `moveSpeed`. |
| `params` | The parameter block, the same object a timeline key's `params` holds (see [Timeline](Timeline.md)). Missing fields keep their current value. |
| `render` | `fullQuality` (0 draft, 1 final), `progressiveQuality` (0..3), `exposureEV`, `bloom`, `analyticShadow`. |
| `livePost` | The realtime post FX settings. |
| `sky` | `layout` (0 procedural, 1 equirect, 2 six faces, 3 merged cube) and the file paths. |
| `timeline`, `mesh` | Paths of the timeline file and the imported mesh. |

A scenario that fails to load leaves the current parameters unchanged.
