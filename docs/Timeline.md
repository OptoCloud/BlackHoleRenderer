# Timeline

A timeline is a list of keyframes. Each key stores a time, a camera pose and a full set
of scene parameters. Playing the timeline interpolates between the keys; rendering it
produces one EXR per frame. The code is `Source/App/Timeline.{h,cpp}` (pure CPU, covered
by `Tests/TestTimeline.cpp`).

## In the GUI

Open Adjustments (Tab) and the **Timeline** page. While Adjustments is open a timeline
dock along the bottom has Play / Pause, Stop, Add key, Append key, Loop and a scrubber
(click or drag to seek; the ticks are the keys).

Timeline page:

- **Keys**: "Add key at playhead" stores the current view and parameters at the
  playhead time (a key within 1e-6 s of an existing one replaces it). "Append key" adds a
  key after the last one, `spacing (s)` later (default 2 s).
- **Record**: drops a key every `key every (s)` seconds (default 0.25) while you fly;
  "Stop recording" adds a final key where the camera stopped. A new recording is
  appended after the existing keys.
- **Playback**: playhead slider, Play / Pause, Stop, Loop. Playback runs in real time.
- **FPS** (1..240, default 30), **Smooth (spline)** (on by default) and **Camera only**
  (off by default: the parameters stored in the keys are animated too; on: only position,
  look direction and field of view, with the current parameters).
- **Key table**: edit a key's time and its event name (shown on the playback strip while
  the timeline plays); Go (seek to it), Set (replace it with the current view and
  parameters, keeping the name), X (delete). "Clear all keys".
- **File**: "Timeline file" path (default `timeline.json`), Save, Load. Save also stores
  the current post grade in the file (`post`); Load restores it when the file has one
  (see [Post-processing](Post-Processing.md)).
- **Render sequence**: output folder (default `frames`), file prefix (default `shot`),
  "Skip frames that already exist (resume)", render size, and "Render sequence
  (background)". The quality is the full-render quality (Draft or Final).

Playback, starting a recording and seeking are disabled while the render is locked (L,
render mode, or a running job); the whole page is disabled while a job runs. Loop, key
spacing and the record interval are saved in `user/settings.json` (section `timeline`).

The Camera page has **Copy pose (timeline key JSON)**, which copies the exact current
pose in the key format, ready to paste into a timeline file.

## JSON format

Shape of the file (placeholders in place of values):

```
{
  "version": 2,
  "fps": 30,
  "smooth": true,
  "animateParams": true,
  "keys": [
    {
      "t": 0.0,
      "pos": [x, y, z],
      "yaw": 0.0, "pitch": 0.0, "roll": 0.0, "fovY": 1.0471975511965976,
      "params": { "spin": 0.9, "diskThickness": 0.05 },
      "name": "periapsis",
      "telemetry": { }
    }
  ],
  "subject": { "sizeM": 2.0, "name": "probe" },
  "post": { }
}
```

| Field | Meaning |
|---|---|
| `fps` | Frame rate of a sequence render. Must be positive; otherwise the current value (default 30) is kept. |
| `smooth` | `true`: cubic Hermite spline; `false`: linear. |
| `animateParams` | `false` = camera only. |
| `keys[].t` | Time in seconds. Keys are sorted on load. |
| `keys[].pos` | Camera position, world units (units of M for the default mass 1), hole-centred Kerr-Schild Cartesian with the spin along +Z. |
| `keys[].yaw`, `pitch`, `roll`, `fovY` | Radians. Forward is `(cos pitch cos yaw, cos pitch sin yaw, sin pitch)`, so yaw turns about +Z. `fovY` is the vertical field of view (default 60 degrees). |
| `keys[].params` | Any subset of the parameter block (names as in `BlackHoleParams`: `mass`, `spin`, `diskEnabled`, `diskInnerRadius`, `diskOuterRadius`, `diskThickness`, `skyExposureEV`, `sunEnabled`, `starEnabled`, `objEnabled`, `skyStarfield`, ...; `center` and `objColor` are 3-element arrays). Fields that are missing keep the value the app had when the file was loaded. |
| `keys[].name` | Optional event name, shown on the playback strip. |
| `keys[].telemetry` | Optional, from an external trajectory simulation (see below). |
| `subject` | Optional: what the tidal numbers refer to (`sizeM` in metres, `name`). |
| `post` | Optional: the post grade that goes with the timeline (the settings object described in [Post-processing](Post-Processing.md#settings-files)). `PostProcessor --effects timeline.json` reads it. |

Every field is optional. A file that cannot be parsed leaves the loaded timeline
unchanged. The same `params` object is used inside scenario files.

### Minimal example

Two keys, camera only, a 4 s move from one side of the hole to a quarter turn around it,
both looking at the centre:

```json
{
  "fps": 30,
  "animateParams": false,
  "keys": [
    { "t": 0, "pos": [50, 0, 15], "yaw": 3.14159265, "pitch": -0.29146, "roll": 0 },
    { "t": 4, "pos": [0, 50, 15], "yaw": -1.57079633, "pitch": -0.29146, "roll": 0 }
  ]
}
```

This is 121 frames (`floor(4 * 30) + 1`). The position is interpolated in Cartesian
coordinates, so with only two keys the camera moves along a straight line; add keys in
between for a curved path. The quickest way to get exact poses is Copy pose on the Camera
page.

## Interpolation

- **Position**: cubic Hermite over the non-uniform key times. The tangent at an interior
  key is `(v[i+1] - v[i-1]) / (t[i+1] - t[i-1])`; it is zero at the first and last key,
  so the motion eases in and out. Linear when `smooth` is false. Keys are hit exactly.
- **Yaw and roll**: unwrapped along the keys first, so they take the short way across
  +-180 degrees.
- **Pitch**: interpolated, then clamped to +-89 degrees.
- **Field of view**: interpolated and clamped to the segment's two key values.
- **Parameters** (when `animateParams` is true): floating-point parameters are
  interpolated and clamped to the segment's two key values (no spline overshoot);
  azimuth-type angles (sun, star and object azimuth, object spin) unwrap like yaw.
  Booleans, integers, `stepSize`, `influenceMul` and `starfieldReach` step: they take
  the value of the segment's start key (the end key once the segment is finished). The
  hole position `center` follows the same spline as the camera, without clamping.
- After evaluation the same limits as the GUI are applied: |a| <= 0.998 M, disk inner
  edge at or outside the ISCO, outer edge at least 2 M beyond the inner one, and the
  object and companion star distance floors.

## Telemetry

A timeline written by an external trajectory simulation can carry per-key physics
telemetry (every field optional):

| Field | Meaning |
|---|---|
| `u` | Camera 4-velocity `[ut, ux, uy, uz]`, contravariant Kerr-Schild, hole-relative, M = 1 units. |
| `speedLocal`, `gamma` | Speed (fraction of c) and Lorentz factor relative to the local ZAMO. |
| `properAccel_g` | Proper acceleration felt, Earth g. |
| `tidal_g`, `tidalAxis` | Tidal acceleration difference across the subject (Earth g) and its stretch axis. |
| `radiationFlux_Wm2`, `temperatureK`, `thrust` | Incident flux, subject temperature, thruster activity 0..1. |

Telemetry is interpolated linearly, only between two keys that both carry it; `u` is
renormalised to a unit timelike vector with the metric at the interpolated position, and
`tidalAxis` is sign-aligned to the first key and renormalised.
When the Camera page's "Use flight velocity" is above 0, the view is rendered from that
4-velocity (aberration and Doppler). Telemetry is shown on the Camera page, in the
playback overlay, and written to the EXR metadata (`telemetry`). It also drives the post
effects: in the app the drivers of the grade come from the telemetry under the camera,
and the PostProcessor reads it from the rendered EXRs (`--stress-from-metadata`,
`--sequence`); see [Post-processing](Post-Processing.md#effects-drivers-and-events).
Moving the camera off the timeline pose drops the telemetry.

## Rendering a timeline

- **GUI**: the Timeline page's "Render sequence (background)", or the main menu's
  RENDER JOB page ("Sequence from a timeline", which loads the timeline file first).
  Output is `<folder>/<prefix>_NNNNN.exr`.
- **Command line**:

  ```
  BlackHoleRenderer --render-sequence timeline.json --out frames --name shot
  BlackHoleRenderer --render-still still.exr --timeline timeline.json --time 2.0
  ```

  See [Headless rendering](Headless-Rendering.md). Headless sequences always skip frames
  that already exist.
