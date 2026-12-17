# Image export

What the renderer writes to disk, what each layer means, and how to look inside a file.
Two kinds of file exist and never mix:

- **EXR**: the scene-linear master. Radiance before exposure, bloom and tone mapping,
  plus data layers and the full metadata. An EXR never holds a tone-mapped or graded
  picture, and nothing in it depends on the monitor.
- **Display pictures** (16-bit PNG, TIFF, JPEG XL, AVIF): the graded, display-referred
  picture, encoded in a chosen colour space and tagged with it. F12 writes one next to its
  EXR; elsewhere they are written only when asked for.

Headless and scripted runs (`--render-still`, `--render-sequence`, `BHR_SHOT`) write EXR
only unless a picture is asked for (`--format`, `--colorspace`, `BHR_SHOT_PICTURE`). The
PostProcessor turns an EXR into a display picture; see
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

## Display pictures

Input: the picture as shown, linear Rec.709, 1.0 = paper white, highlights above 1 up to the
tone map's headroom (peak / paper white on an HDR output or for an HDR colour space, else 1).
It is converted to the colour space on the CPU (3x3 matrix from the primaries, then the
transfer function) and quantised with round-to-nearest; out-of-range values are clipped in
integer files and kept in float files.

| Colour space (`--colorspace`, settings name) | Primaries | Transfer | Formats |
|---|---|---|---|
| `srgb` (default) | Rec.709 | sRGB curve | PNG, TIFF, JPEG XL, AVIF |
| `display-p3` | P3-D65 | sRGB curve | PNG, TIFF, JPEG XL, AVIF |
| `lin-rec709`, `lin-rec2020` | Rec.709, Rec.2020 | linear, 1.0 = paper white | PNG (16-bit, clipped at 1), TIFF and JPEG XL (32-bit float, unclipped), AVIF |
| `rec2020-pq` (HDR10) | Rec.2020 | SMPTE ST 2084, paper white in nits | PNG, JPEG XL, AVIF |
| `rec2020-hlg` | Rec.2020 | BT.2100 HLG on a display of the given peak | PNG, JPEG XL, AVIF |
| `scrgb` | Rec.709 | linear, 1.0 = 80 nits | TIFF, JPEG XL (float only) |

Tags written: PNG `cICP` always, plus the `sRGB` chunk (sRGB) or an ICC v4 profile (the other
SDR and linear spaces), plus `mDCV` and `cLLI` for PQ and HLG; TIFF an ICC profile (TIFF has
no tag for PQ or HLG, so those are refused); JPEG XL its own colour encoding and intensity
target; AVIF `nclx` and `clli`. Wide-gamut spaces re-express the renderer's Rec.709 colours;
they add none. Paper white (default 203 nits, BT.2408) and peak (default 1000 nits) apply to
the HDR spaces only. JPEG XL is lossless by default; AVIF (12-bit, quality 90) needs a build
configured with `BHR_EXPORT_AVIF=ON` ([Building](Building.md)).

What "the picture as shown" is, per writer:

- **F12** (and `BHR_SHOT_PICTURE`): the shown post chain's image when post FX are on; in the
  full render its composite (exposure, bloom, tone map), the CPU grade when it is shown, or
  the debug view; in the preview and the sky view the linear image through the same
  exposure and Reinhard curve as the display pass (computed on the CPU). On an HDR output
  (with "HDR display: Rec.2020 PQ at its levels", on by default) the picture is Rec.2020 PQ
  at the display's paper white and peak (paper white times the output's headroom), in the
  chosen format if it carries PQ, else PNG.
- **Render mode, Save picture**: the finished render as shown, in the chosen format and
  colour space (the HDR switch does not apply).
- **`--render-still`, `--render-sequence` with `--format` / `--colorspace`**: the full
  render's composite; for an HDR colour space the composite rolls off to peak / paper white.
- **PostProcessor**: its grade (at gamma 1 unless `--gamma` is given), see
  [Post-processing](Post-Processing.md).

File names: the picture sits beside its EXR, same stem, the format's extension
(`screenshots/20261217_101500_view.exr` and `..._view.png`; `out.exr` and `out.tif`).

Read back and checked on this machine: PNG (libpng read-back, Python OpenCV 16-bit samples,
the chunk list and `cICP` bytes), TIFF (libtiff read-back, OpenCV, Pillow sees the ICC
profile; Pillow cannot open float RGB TIFF), JPEG XL (libjxl read-back only). How a viewer
shows a tagged file (Windows Photos, browsers, Photoshop, an HDR display) is not verified.

## Who writes what

| Trigger | File |
|---|---|
| `--render-still`, `--render-sequence`, still and sequence jobs, render mode "Save EXR" | The layout above (`--single-part`, `--data-layers none\|standard\|observer` on the command line). The CPU grade of render mode is no longer stored in the EXR. With `--format` / `--colorspace`, also the display picture beside each EXR. |
| Render mode "Save picture" | `renders/<stamp>.png` (or the chosen format, beside the EXR's name): the display picture. |
| `BHR_SHOT` | `auto_shot.exr`: the beauty part only (the full render's linear image, or the preview's with `BHR_SHOT_PREVIEW`), with metadata. `BHR_SHOT_RAW=1` adds `auto_shot_raw.exr` with the data part, `BHR_SHOT_PICTURE=1` adds `auto_shot.png`, the display picture. |
| F12 / Screenshot button | Two files, same stem: `screenshots/<stamp>_view.png` (or the chosen format), the display picture above; and `screenshots/<stamp>_view.exr`, the beauty part only, with metadata. The EXR is the scene-linear source of the picture on screen: the full render's HDR image in the full render (also in a debug view), else the preview's or the sky view's linear image. Never the post chain's grade, the tone-mapped composite or a debug heatmap. |
| `BHR_VR_SHOT` | `vr_left.exr`, `vr_right.exr`: each eye's linear traced image, beauty part only (post effects are not applied). |
| PostProcessor | Reads part `beauty` (or the base `R G B` of an older single-part file). An `.exr` output is the input carried through (all parts, attributes and the JSON) with the grade it applied recorded in `bhr:post`; the graded picture goes to a display file (an output path ending in `.png`, `.tif`, `.jxl` or `.avif`, `--picture PATH`, `--format F` beside the EXR, or the legacy 8-bit `--png PATH`) in `--colorspace`. |

Files written before this layout (single part, `R G B A`, `hitMask.Y`, `closestR.Y`, ...)
still load in the PostProcessor and `tools/exrinfo.py`.
