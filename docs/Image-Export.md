# Image export

What the renderer writes to disk, what each layer means, and how to look inside a file.
Two kinds of file exist and never mix:

- **EXR**: the scene-linear master. Radiance before exposure, bloom and tone mapping,
  plus data layers and the full metadata. An EXR never holds a tone-mapped or graded
  picture, and nothing in it depends on the monitor.
- **Display pictures** (PNG and the other display formats): the graded, display-referred
  picture, written only when asked for.

Headless and scripted runs (`--render-still`, `--render-sequence`, `BHR_SHOT`) write EXR
only. The PostProcessor turns an EXR into a display picture; see
[Post-processing](Post-Processing.md) and [Headless rendering](Headless-Rendering.md).

## EXR layout

A render is a multi-part OpenEXR file (OpenEXR 2 or later; Blender, Nuke, oiiotool, DJV,
tev and mrv2 read it). Parts keep the order they were written in, so every layer picker
shows the beauty first. A reader that only knows single-part files sees part 0, the beauty.

| Part | Channel | Type | Content |
|---|---|---|---|
| 0 `beauty` | `R G B` | half | Scene-linear radiance, linear Rec.709 / sRGB primaries, D65 white (`chromaticities` is set). Before `exposureEV`, bloom and tone mapping. No alpha. Values above the half range (65504) are clamped to 65504. |
| 1 `data` | `closestR.Z` | float32 | Smallest Kerr radius the pixel's centre ray reached, in scene units (the hole's mass is `blackHole.mass`). Absorbed rays: the outer horizon radius. Rays handled by the closed-form far field: the flat-space impact parameter. Untraced pixels: 0. |
| | `escapeDir.X .Y .Z` | float32 | Unit direction the centre ray left the hole's field in, Kerr-Schild world axes (spin along +Z). 0 0 0 unless the centre ray escaped. |
| | `hit.id` | float32 | What the centre ray did, see the table below. |
| | `hit.maxed` | float32 | 1 when any ray of the pixel ran out of integrator steps (it added black to the average), else 0. |
| | `samples.count` | float32 | Rays traced for the pixel (adaptive supersampling); 0 = the pixel was not traced. |
| | `steps.count` | float32 | Integrator steps of the centre ray; 0 for the closed-form far field. |
| | `obsDir.X .Y .Z` | float32 | Optional (`--data-layers observer`): the direction the pixel's light arrives from, a unit vector in the observer's rest frame (after aberration) with world-aligned axes. |

`hit.id` values (also in the data part's `bhr:hitClasses` attribute):

| Value | Meaning |
|---|---|
| 0 | Not traced (the render did not reach the pixel) |
| 1 | Absorbed by the hole |
| 2 | Escaped to the sky |
| 3 | Ran out of integrator steps (radiance unknown, black) |
| 4 | Hit the disk, the companion star or the scene object |

All data layers describe the pixel's **centre ray**; the beauty averages every ray of the
pixel. Ids and counts are float32 so every reader shows them; they are exact up to 2^24.

`--single-part` writes the same channels into one part instead: the beauty as `R G B`
and the data layers as `data.closestR.Z`, `data.hit.id`, and so on. Use it only for tools
that cannot read multi-part files.

Compression: PIZ for the beauty (lossless, good on noisy half data), ZIP for the data part.
Files are written to `<name>.tmp` next to the target and renamed over it when complete, so
an interrupted render never leaves a truncated file under the final name (a resumed
sequence then renders that frame again).

### Precision

The full render keeps the exit direction in float32 on the GPU (16 bytes per pixel, 8 more
than half precision: +66 MB at 3840x2160). In half precision the unit vector was quantised
to about 5e-4, 0.03 degrees, more than a pixel at 4K with a 60 degree field of view.

## Metadata

Part 0 carries the metadata twice:

- `comments`: one JSON block (the PostProcessor and older scripts read it).
- Typed attributes: every value of that JSON as its own header attribute named `bhr:` plus
  its path, for example `bhr:blackHole.spin` (double), `bhr:camera.position` (V3d),
  `bhr:observer.relativeToHovering.gamma` (double), `bhr:job.frame` (double). Numbers are
  doubles, booleans int 0/1, 3-vectors V3d, other arrays one attribute per element
  (`bhr:observer.u.t` ...).

Also on part 0: `chromaticities`, `bhr:colorSpace` (`lin_rec709`), `bhr:reference`
(`scene`) and a one-line `bhr:beauty` statement. The data part carries `bhr:layers` (what
each layer holds) and `bhr:hitClasses`.

The JSON blocks:

| Block | Content |
|---|---|
| `renderer`, `exposureEV`, `bloom` | The look settings, NOT applied to the beauty. |
| `blackHole` | mass, spin, spinPerMass, influence radius, step size, max steps, ssaa, disk settings, photon ring gain, camera hover and velocity blend, horizon, isco. |
| `params` | Every scenario parameter, in the format of the timeline files ([Timeline](Timeline.md)). |
| `camera` | position (world), forward, orientation (quaternion w x y z), basisRight / basisUp / basisForward (the view axes), fovY (radians), fovYDeg. |
| `observer` | positionRel (camera minus hole), kerrRadius, horizon, `u` (the camera observer's 4-velocity u^mu, Kerr-Schild, the one the rays are traced from), source (`camera`, `timeline` or `flight`), hover, velocityBlend; `relativeToHovering` and `relativeToSliceNormal`: speed (c), speedDeficit (1 - v, exact at high gamma) and gamma relative to the hovering observer (fixed position, turning with the frame dragging) and to the Kerr-Schild slice-normal observer. |
| `forces` | `hoverGravity`: the proper acceleration needed to hold position here (magnitude in c^2 per scene unit, direction in world axes, pointing away from the hole). A ship in free fall feels none of it. From the timeline when present: properAccel_g (felt acceleration, Earth g), thrust, tidal_g, tidalAxis. In flight mode: freeFall (gravity on, between thrusts). |
| `ship` | Flight mode only: gravity, stabilize, thrustSetting (c^2 per scene unit), timeRate, spinRate (yaw, pitch, roll, rad/s), orientation (quaternion), properTime, and the momentum (covariant p_mu with gravity, proper velocity without). |
| `time` | timeline (seconds on the timeline clock); ship (proper time flown with gravity, flight mode). The spacetime is stationary, so no separate coordinate time exists. |
| `telemetry`, `subject` | Only when the timeline carries them ([Timeline](Timeline.md)). |
| `job` | kind, quality, tracedSsaa, traceSeconds, gpu; sequences also frame, frameCount, time, fps. |

## Inspecting a file

```
python -I tools/exrinfo.py render.exr               # parts, attributes, per-channel type and min/max/mean
python -I tools/exrinfo.py render.exr --comments    # the JSON block, indented
python -I tools/exrinfo.py render.exr --part data --attrs-only
```

`tools/exrinfo.py` needs `pip install OpenEXR numpy`. Other tools: `oiiotool --info -v
render.exr` (OpenImageIO), `exrheader render.exr` (OpenEXR tools). In Python:

```python
import OpenEXR
f = OpenEXR.File("render.exr", separate_channels=True)
print([p.name() for p in f.parts])            # ['beauty', 'data']
hit = f.parts[1].channels["hit.id"].pixels      # float32, height x width
```

## Who writes what

| Trigger | File |
|---|---|
| `--render-still`, `--render-sequence`, still and sequence jobs, render mode "Save EXR" | The layout above (`--single-part`, `--data-layers none\|standard\|observer` on the command line). The CPU grade of render mode is no longer stored in the EXR. |
| `BHR_SHOT` | `auto_shot.exr`: the beauty part only (the full render's linear image, or the preview's with `BHR_SHOT_PREVIEW`), with metadata. `BHR_SHOT_RAW=1` adds `auto_shot_raw.exr` with the data part. |
| F12 / Screenshot button | `screenshots/<stamp>_view.exr`: the beauty part only, with metadata. It is the scene-linear source of the picture on screen: the full render's HDR image in the full render (also in a debug view), else the preview's or the sky view's linear image. Never the post chain's grade, the tone-mapped composite or a debug heatmap. |
| `BHR_VR_SHOT` | `vr_left.exr`, `vr_right.exr`: each eye's linear traced image, beauty part only (post effects are not applied). |
| PostProcessor | Reads part `beauty` (or the base `R G B` of an older single-part file). An `.exr` output is the input carried through (all parts, attributes and the JSON) with the grade it applied recorded in `bhr:post`; the graded picture goes to a display file (`--png PATH`, or an output path ending in `.png`). |

Files written before this layout (single part, `R G B A`, `hitMask.Y`, `closestR.Y`, ...)
still load in the PostProcessor and `tools/exrinfo.py`.
