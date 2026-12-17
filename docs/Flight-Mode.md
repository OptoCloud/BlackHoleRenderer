# Flight mode

Flight mode turns the free-fly camera into a ship. Without it the keys move the camera
directly; with it the keys fire thrusters, so speed and spin persist until you counter
them. Interactive desktop sessions start with it on; its on/off state is saved, so once
you turn it off it stays off at the next start. Headless runs and `BHR_SHOT` captures keep
the plain camera.

Code: `Source/App/FlightModel.{h,cpp}` (settings, state, one frame of flight) and
`Source/Physics/Ship.h` (the relativistic mechanics). Both are unit-tested
(`Tests/TestFlightModel.cpp`, the `Ship` suite).

## Status

Camera roll, thrusters, stabilised RCS and the flight HUD have had little hands-on testing in
the running app. Expect rough edges.

## Turning it on

- Press **G** in the view, or tick **Thrusters** on the Adjustments **Flight** page.
- Turning it on switches the camera to free-fly and resets the ship's speed, spin and
  ship time. Turning it off stops the ship.
- It cannot be toggled while the render is locked (L, render mode, or a job).
- Flying needs the free-fly camera: switching to orbit (O) suspends it (the ship and
  the HUD stand still) until you switch back with F.
- The on/off state is saved with the other flight settings (`flight.on`) and restored at
  the next start; a settings file without it starts in flight mode. Switching it on with
  G turns the corner HUD and the cockpit on; the start-up switch leaves the HUD toggles as
  saved.
- Applying a preset or loading a scenario stops the ship at the new camera position
  (flight mode stays on or off as it was).

## Controls

| Input | Effect |
|---|---|
| W / S | Thrust forward / back along the ship's own axis. |
| A / D | Thrust left / right. |
| Space / Left Ctrl | Thrust up / down. |
| Left Shift (hold) | 4x thrust. |
| Mouse wheel | Thrust level, x1.1 per notch (0.0005 to 2). |
| Mouse | Adds pitch and yaw spin, scaled by "Mouse authority". |
| Q / E | Adds roll spin (2.5 rad/s^2). |
| X (hold) | Brake: removes speed at the thrust rate (never past rest) and damps spin strongly. |
| Z | Stabilised RCS on / off. |
| V | Level the horizon in the HUD reference, and stop the spin. |
| B | HUD reference: disk plane or the hole. |
| H | Cockpit overlay on / off. |

All keys are rebindable (see [Running](Running.md#key-bindings)).

Spin persists. With **stabilised RCS** on (the default) the ship damps its own spin at
the "Spin damping" rate; with it off the ship keeps turning until you counter it.

While the pause menu (Escape) is open the ship stands still. While the Adjustments panel
(Tab) is open the mouse belongs to the panel but the keys still fly the ship.

## Flight page settings

| Setting | Range | Default | Meaning |
|---|---|---|---|
| Thrusters | | off | Flight mode. |
| Gravity acts on the ship | | off | Opt-in: the ship follows a geodesic of the hole (see below). |
| Thrust | 0.0005..2 c^2/M | 0.02 | Proper acceleration of the thrusters. |
| Time rate | 0.1..100 M per second | 5 | Ship (proper) time that passes per real second. An orbit at r = 10 M takes about 200 M. |
| Spin damping | 0..8 /s | 1.5 | How hard stabilised RCS damps spin. |
| Stabilised RCS | | on | See above. |
| See from the ship's frame | | on | Render with the ship's 4-velocity: aberration and Doppler shift from its motion. |
| Mouse authority | 0.5..12 | 4 | Spin gained from mouse movement. |
| Stop ship | | | Zero speed and spin at once. |
| HUD reference | | Disk plane | Disk plane, or The hole (like a planet). |
| Distance units, Speed units | | Auto | Units of the HUD and the status bar. Physical units follow from the hole's mass (Objects page, "Hole mass log10(M/Msun)"). Distances: M, m, km, AU, light-years, parsecs, kpc, Mpc, Gpc; Auto shows M within 1000 M of the hole, then m, km, AU, light-years below 1 LY, then pc, kpc, Mpc and Gpc in steps of 1000. |

The settings from Gravity to Mouse authority are disabled while flight mode is off. A
readout shows the speed (as a fraction of c with gamma near light speed) and the ship
time flown with gravity on. The settings, the HUD reference and the units are saved in
`user/settings.json` (sections `flight` and `units`).

## The mechanics

Thrust is a **proper acceleration in the ship's rest frame**: each frame adds rapidity
equal to thrust times the ship time elapsed. Speed therefore approaches c and never
reaches it. (Without gravity the Lorentz factor is capped at 1e12 so the numbers cannot
overflow; the speed is then still below c. With gravity it is capped at 1e6 against the
hovering observer, 1 - v = 5e-13: beyond that the thrust's projection into the ship's rest
space and the mass shell lose their digits in double precision. Switching gravity on above
the cap brings the ship down to it, keeping its direction. One frame adds at most 100 of
rapidity.)

- **Without gravity** (default): special relativity in the scene's coordinates. The
  state is the proper velocity (gamma v); the position advances by it times the ship
  time. The HUD speed is `|u| / sqrt(1 + |u|^2)`.
- **With "Gravity acts on the ship"**: the ship is a unit-mass body on a timelike
  geodesic of the Kerr-Schild metric. Thrust is projected into the ship's rest space and
  changes its covariant momentum; the brake slows it toward rest relative to the hovering
  observer (fixed radius and latitude, co-rotating with the frame dragging). The HUD speed
  is the one that hovering observer measures. The ship falls, orbits, and is dragged around
  a spinning hole.
- **Orbits keep their parameters.** While no force acts (no thrust, no brake) the ship
  coasts, and an established orbit stays the same orbit: its energy, angular momentum about
  the spin axis, Carter constant and mass shell are kept to round-off, and its shape and
  apsides do not drift, over as many orbits as you care to watch. The only change is the real
  one: the periapsis advances (and around a spinning hole the orbital plane precesses) as
  general relativity says. The path does not depend on the frame rate or the time rate.
  How: a symplectic, order-6 integrator (Gauss-Legendre) on a fixed grid in a rescaled time,
  about 256 steps per revolution at any radius; the frame only chooses which instant is shown
  (see [Physics](Physics.md#the-ship)). A thrust or a brake starts a new coast from where
  the ship is. At most 4096 steps are taken per frame; beyond that (not reachable with the
  time rate's range) the ship falls behind real time but stays on its orbit.
- If the ship reaches 1.02 times the horizon radius, gravity on the ship is switched off,
  the ship is stopped, and a message says so.
- Should the ship's state ever become non-finite (a numerical failure), it is not handed to
  the camera: the ship is stopped where it was, a message says "The ship's state became
  non-finite and was reset", and the log has a warning.
- Limits: the ship's attitude is not affected by gravity (no geodetic or frame-dragging
  precession of its axes).

With "See from the ship's frame" on, the observer used for rendering is the ship itself:
the Camera page's "Use flight velocity" blend is held at 1 while flying and restored
afterwards.

## HUD

The flight instruments belong to the realtime view in flight mode only; a full render is
not flown and stays clean.

- **Corner HUD** (on by default; Overlays): render state and render size, frame rate with
  a frame-time trace, position (r, r - r+, latitude) and attitude (yaw, pitch, roll, FOV),
  and a key hint.
- **Cockpit** (H, off by default): reticle; pitch ladder whose zero line is labelled
  DISK PLANE or HORIZON and which rolls with the ship; altitude tape (r - r+) and speed
  tape; heading strip; PROGRADE and RETROGRADE markers at the direction of travel and its
  opposite (clamped to the screen edge, dimmed, when off screen).

HUD reference (B):

- **Disk plane**: pitch and heading in the scene's axes; the zero line is the equatorial
  plane.
- **The hole**: as if the hole were a planet. Down is toward the hole, pitch is measured
  from the local horizon, heading clockwise from north (the spin axis), east is the
  direction of the spin. V then levels to that local horizon.

The HUD is drawn on the window only and is never part of a saved render or screenshot.
