# VR

The renderer can drive a headset through SteamVR (OpenVR). VR uses the fast fp32
preview tracer for both eyes; the full-quality fp64 render is desktop only.

## Starting VR

| Way | Effect |
|---|---|
| `BlackHoleRenderer --vr` or `BHR_VR=1` | SteamVR headset. |
| Main menu, VIRTUAL REALITY, "Enter VR (SteamVR)" | The same, from the GUI. |
| `BlackHoleRenderer --vr-sim` or `BHR_VR=sim` | A simulated headset (2016 x 2240 per eye, 90 Hz), for development without hardware. Not offered in the GUI. |

VR has to be chosen before Vulkan starts, so entering or leaving it tears the app down
and starts it again. VR starts straight in the scene (no main menu). Leave VR from the
pause menu (Escape), "Exit VR"; that lands on the main menu.

If the SteamVR runtime is not installed, no headset is detected, or SteamVR fails to
start, the app logs why and runs on the desktop instead. Builds without OpenVR offer only
the simulated headset. VR cannot be combined with a headless job.

## What runs in VR

- Each eye is traced by its own progressive fp32 tracer (`BHR_VR_FP64=1` switches to the
  fp64 preview shader, much slower). Rays passing far from the hole use a closed-form
  far-field formula instead of the integrator ("Analytic far field").
- The sky defaults to the baked cubemap in VR (a single texture fetch instead of the
  per-ray procedural sky), unless `BHR_SKY` is set; the "Procedural sky" checkbox turns
  the per-ray sky back on.
- The desktop camera (orbit or free-fly, mouse and keyboard) is the rig: the headset's
  tracking space rides on it, so the keyboard still flies you around while you look about.
- With post FX off each eye is shown through the desktop preview's display transform:
  the full render's exposure (Render mode, "Exposure EV") and Reinhard curve, no bloom.
- An eye rendered below full size is not stretched to the full eye size before it is handed over:
  it is copied 1:1 into the top-left of the eye image and SteamVR is given that rectangle
  as the texture bounds, so the compositor resamples the picture once (for its lens
  distortion) instead of twice.
- Pixels the headset's lenses never show (SteamVR's hidden-area mesh) are drawn black and
  never traced; the log reports the share per eye. `BHR_VR_HIDDEN_AREA=0` turns this off,
  `=flip` mirrors the mesh vertically (the mesh is taken as v down from the top; flip it if
  the black band shows up at the wrong edge). The simulated headset has no mesh unless
  `BHR_VR_SIM_HIDDEN=1`, which gives it a stand-in (an ellipse and a nose cut-out).
- The window mirrors both eyes side by side, or only the left one ("Mirror both eyes").
- The eyes are 8-bit sRGB (OpenVR has no HDR output) and keep the output dither. While VR
  is on the desktop window also uses its 8-bit swapchain; it returns to the deeper or HDR
  output after VR ([HDR output](HDR-Output.md)).
- Render mode, quick render, screenshots (F12) and full screen are not available in VR.

With post FX on, the lens bloom needs a kernel spectrum for the eye's size. Each of the
three resolution levels has its own, built once on a background thread (at the start, and
again when a bloom or lens setting changes) and shared by both eyes, so a level switch does
not stall. Until the first one is ready the eyes get the pyramid bloom.

## Frame-rate governor

The governor holds a target frame rate with two controls. The fine one is the ray density:
how many of the expensive near-hole rays are traced each frame. Far rays are always drawn at
every pixel. The coarse one is the eye resolution, which moves only between three levels,
0.6, 0.8 and 1.0 of the headset's full size per axis ("Resolution" set to Auto; it can also
be pinned to one level).

- A level steps down when the near-hole density is used up (50 %, or the "Lowest ray density"
  if that is higher) and frames have been late for a second, and up when (nearly) every ray
  is traced and the whole frame, scaled by the next level's area, would still have fitted
  for four seconds. Switches are at least four seconds apart (a frame rate below the floor
  does not wait), and a step up that has to be taken back doubles the wait before the next
  one. Stepping up needs the GPU timestamps: wall time never shows the headroom.
- It steers by what a frame costs, not by how far apart frames are: the GPU time of the
  previous frame's command buffer (timestamps) plus the CPU time spent recording it, aimed
  10 % under the frame interval to leave room for the compositor. The time between frames
  is a multiple of the display refresh under SteamVR's pacing and hides spare headroom.
  Without GPU timestamps it falls back to the time between frames. The VR page shows both
  ("Rendering" is the frame rate, "Cost" what the governor sees).
- Target: half the headset's display rate (at least 30 fps) by default.
- Hard floor: 24 fps. A frame slower than that cuts the budget at once (to 70 %, to 50 %
  when it repeats).
- More than 8 % slower than target twice in a row: the ray density shrinks in proportion.
  Clearly faster (12 % headroom): it grows 3 % a frame. On target: it probes upward
  slowly below a ceiling set at the last overrun (SteamVR locks a late app to a fraction
  of the display rate, which would otherwise hide spare headroom).
- Lone stalls (a file dialog, a shader compile) are ignored.

## VR page (Adjustments)

Shown only in VR.

| Setting | Range | Default | Meaning |
|---|---|---|---|
| Target FPS | 24..display rate (at least 60) | half the display rate, at least 30 | Governor aim. Lower = sharper. |
| Resolution | Auto, 0.6, 0.8, 1.0 | Auto | Eye resolution as a fraction of full size per axis: the governor picks the level, or one is held (saved as `vr.resolution`). |
| Lowest ray density | 1/12..1 | 0.4 | Smallest share of near-hole rays traced per frame; the rest is filled in from neighbours and earlier frames. |
| Fewer rays off-centre | on/off | on | Thins the near-hole rays away from where the head faces (fixed to the head; the headsets this runs on report no gaze). The analytic far field stays at every pixel, the filled-in pixels come from their neighbours (saved as `vr.foveated`). |
| Full density within (deg) | 0..60 | 20 | Angle from the head's forward direction traced at the governor's density (`vr.foveaInnerDeg`). |
| Falloff width (deg) | 1..60 | 25 | Over how many further degrees the density falls, smoothly (`vr.foveaWidthDeg`). |
| Density at the edge | 0.05..1 | 0.35 | The share of the density left beyond that; no pixel drops below 1 ray in 32 through this (`vr.foveaEdge`). |
| Automatic far-field radius | on/off | off | Takes the radius from the pixel size, as the desktop preview does: the closed form stays within a quarter pixel at the centre (up to one pixel where "Fewer rays off-centre" thins the most). Saved as `vr.weakFieldM = -1`. Slower, see below. |
| Analytic far field (M) | 0..1e6 | 12 | The fixed radius, used with the automatic one off: rays farther than this from the hole (and clear of the disk and objects) use the closed-form formula. 0 = integrate every ray. |
| Max geodesic steps | 8..192 | 192 | Rays that run out are drawn black. |
| World scale (M per metre) | 0.01..100 | 1 | How far one metre of head movement (and your eye separation) reaches in the scene. |
| Show the GUI in the headset, HUD while flying | | on, on | The in-headset panel (see below). |
| Panel width, Panel distance | 0.6..3 m, 0.8..4 m | 1.6 m, 1.7 m | Size and distance of the menu panel. |
| HUD field of view | 40..160 deg | 90 | How far around you the flying HUD wraps: a curved sheet at the panel distance, centred on where the head looks. Prograde/retrograde, the pitch ladder and the heading are read against the head. |
| Turn rate (deg/s) | 10..360 | 70 | The turn rate a held right stick builds up to (reached in about a quarter of a second). |
| Recenter | | | Make the current head position and facing the camera's (yaw only, the horizon stays level). |
| Mirror both eyes | | on | Desktop mirror: both eyes side by side, or the left eye only. |
| Post FX (bloom, tone map, grain) | | off | The GPU post grade per eye. The same switch and settings as the Post FX page ("Enable post FX"); the full grade applies, not only the three effects named. |

Readouts show the headset, runtime, eye size, tracer precision, frame rate, traced size
and ray density, and the controllers' state. Target FPS, the two floors, max steps, the
far-field radius, turn rate, the two in-headset switches and "Mirror both eyes" are saved
in `user/settings.json` (section `vr`). The target FPS is saved only once you move its
slider (`vr.targetFpsChoice`, 0 = not chosen); until then it is half the headset's refresh
rate, at least 30. A `BHR_VR_*` value given at launch beats the saved one for that run only
and is not written to the file. The file also keeps world scale (`vr.worldScale`), panel
width (`vr.panelWidthM`) and distance (`vr.panelDistM`). VR uses thrusters even when
desktop flight mode is off and preserves that desktop preference.

### The far-field radius

The automatic radius needs the closed form to stay within a quarter pixel at the centre. With
the exact Schwarzschild bending and the spin terms ([Physics](Physics.md#weak-field-shortcut-far-rays))
that is about 24, 25 and 27 M for spin 0.9 at the simulated headset's 0.6, 0.8 and 1.0 levels, and
44 M at 0.01 degrees per pixel (it was 45, 50 and 54 M, and 99 M, with the old series). The
default disk's outer edge plus 4 M (24 M) is always integrated, so with the disk on the automatic
radius costs little more than the fixed 12 M; without a disk it is the larger of the two. A camera
closer to the hole than the radius integrates every ray. It stays off by default.

The fixed 12 M is coarse for a fast-spinning hole without a disk: at spin 0.9 the closed form is
off by up to about 3 pixels of the simulated headset at that radius (0.1 pixel at 24 M). Raise it
or switch the automatic radius on if a ring shows in the stars.

### Fast flight

When the ship moves fast enough, the rays looking back are redshifted below anything visible and
are not traced at all ([Physics](Physics.md#redshift-cull)). This starts near gamma 30 straight
behind (about 190 with post FX on) and covers more of the view the faster you go: at gamma 1000,
everything more than about 20 degrees off the direction of travel (50 with post FX on).

## Controllers and in-headset GUI

Controller input, the in-headset panel and the hand pointer are implemented but have not been
checked on real hardware: the pointer's logic is tested on the CPU
(`Tests/TestVrPanel.cpp`, `Tests/TestVrPointer.cpp`), everything that talks to SteamVR has
never run against a headset (the simulated headset has no controllers and no overlays).
Input uses the legacy OpenVR controller state.

| Input | Effect |
|---|---|
| Left stick | Thrust forward / sideways, in the direction the head looks (levelled). It adds speed (flight mode's thrusters): letting go keeps the speed, the other way slows you. |
| Right stick | x: adds turn rate (stabilised RCS damps it); y: thrust up / down. |
| Right trigger / left trigger | Sprint thrust (4x) / brake. |
| Right menu or A button | Open or close the menu (same as Escape). |
| Left menu or A button | Recenter. |
| Menu open: point either controller at the panel | A short beam from the controller and a dot on the panel show where it points. |
| Menu open: trigger | Left click. A press stays with the panel until released, also when the ray slides off it (drag a slider past the edge). |
| Menu open: trigger with the thumb resting on the stick or pad | Right click. |
| Menu open: stick up / down | Scroll the panel under the ray. |

With "Show the GUI in the headset" on, the menu opens as a SteamVR overlay panel fixed in
front of where you were facing, and the HUD can ride with the head while flying (the HUD is
not pointable).

One hand is the mouse at a time: the one holding a button, else the one that moved onto the
panel last. While no hand is on the panel the desktop mouse drives the GUI as usual. The ray
starts at the controller model's "tip" (the grip pose until the model has loaded), and the
controller buzzes briefly on moving onto the panel and on a press.

Unchecked on a headset: the aim direction with the different controllers, the look and
position of the beam and dot, the strength of the haptic ticks, and whether the sticks and
thumb-touch report as expected through the legacy input.

## Debugging and measuring

The `BHR_VR_*` environment variables (listed in
[Environment variables](Environment-Variables.md#vr)) pin the governor, log its stats,
trace the eyes in fp64, size the simulated eyes, or capture both eyes: `BHR_VR_SHOT=<frame>`
writes `vr_left.exr` and `vr_right.exr` (each eye's linear traced image at its traced
size, after post FX if on) and exits. To look at a shot:

```
PostProcessor vr_left.exr vr_left_out.exr --png left.png --tonemap none --no-bloom
```

"Resolution" and "Lowest ray density" decide the picture near the hole on a high-resolution
headset: pin a higher level or raise the density floor to keep it sharp and let the frame rate drop instead (the compositor
reprojects). This trade-off has not been checked on real hardware yet.
