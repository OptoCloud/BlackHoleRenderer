# Flight mode

Flight mode turns the free-fly camera into a ship. Without it the keys move the camera
directly; with it the keys fire thrusters, with optional automatic braking when you release the keys. Interactive desktop sessions start with it on; its on/off state is saved, so once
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
| Mouse wheel | Local thrust, x1.1 per notch (0.00005 to 0.01). |
| Mouse | Adds pitch and yaw spin, scaled by "Mouse authority". |
| Q / E | Adds roll spin (2.5 rad/s^2). |
| X (hold) | Brake: removes speed at the thrust rate (never past rest) and damps spin strongly. |
| Z | Stabilised RCS on / off. |
| V | Level the horizon in the HUD reference, and stop the spin. |
| B | Cycle disk plane, home hole and automatic orbit reference. |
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
| Gravity acts on the ship | | off | Enable Kerr gravity at the hole or local gravity near a generated body. |
| Local thrust | 0.00005..0.01 c^2/M | 0.003 | Proper acceleration of the thrusters. Saved as flight.localThrust. |
| Auto-brake in free space | | off | Opt in to braking on release with gravity off. Saved as flight.brakeOnRelease. The previous default-on assist setting is ignored. |
| Time rate | 0.1..100 M per second | 5 | Ship (proper) time that passes per real second. An orbit at r = 10 M takes about 200 M. |
| Spin damping | 0..8 /s | 1.5 | How hard stabilised RCS damps spin. |
| Stabilised RCS | | on | See above. |
| See from the ship's frame | | on | Render with the ship's 4-velocity: aberration and Doppler shift from its motion. |
| Mouse authority | 0.5..12 | 4 | Spin gained from mouse movement. |
| Stop ship | | | Zero speed and spin at once. |
| HUD reference | | Automatic orbit | Follow the local vertical in orbit, or select a fixed reference. |
| Adaptive thrust | | on | Scale ordinary maneuvering thrust for local conditions. |
| 3D cabin (desktop) | | off | Use the mesh and instrument panel instead of the fighter HUD. |
| Distance units, Speed units | | Auto | Units of the HUD and the status bar. Physical units follow from the hole's mass (Objects page, "Hole mass log10(M/Msun)"). Distances: M, m, km, AU, light-years, parsecs, kpc, Mpc, Gpc; Auto shows M within 1000 M of the hole, then m, km, AU, light-years below 1 LY, then pc, kpc, Mpc and Gpc in steps of 1000. |

The settings from Gravity to Mouse authority are disabled while flight mode is off. A
readout shows the speed (as a fraction of c with gamma near light speed) and the ship
time flown with gravity on. The settings, the HUD reference and the units are saved in
`user/settings.json` (sections `flight` and `units`).

## Interstellar navigation

Open **Tab > Flight > Systems and warp**. **Warp autopilot** selects a generated
star. **Jump** remains an instant shortcut. The list needs the procedural sky and
a populated local star field. Within 0.01 pc of the nearest star, its planets appear
with orbital distances and moon counts. **Approach** selects a planet. The two bodies with the largest angular radii stream orbital maps at a fixed
epoch. A worker uses the preview's terrain, biome, crater and atmospheric weather
models. The GPU samples these maps in body coordinates. Simple lit spheres cover
distant bodies and the first frames during generation. Above about 0.34 degrees
of angular radius the first map is 128 x 64. Above 2.58 degrees it refines to
512 x 256. The live path still uses spherical silhouettes and fixed illumination.
Local terrain geometry, atmospheric scattering and moving water remain in the preview.

Release the movement keys to coast. **X** applies braking thrust. Stabilised
RCS damps rotation independently. During local coasting below 0.99 c, the
desktop console shows stopping distance and real seconds to rest at current
thrust and time rate, assuming a continuous brake without sprint or gravity. Inertial flight remains the default even if
an older settings file saved the previous automatic braking default.

Warp autopilot leaves gravity mode and plans from the current proper velocity.
Outward motion counts toward clearance. During a clearance burn the ship
steers toward the escape vector while directional jets spool up and down.
Guidance preserves incoming spin, limits commanded turns to about 32 degrees
per second and countersteers to settle any overshoot. The ship coasts through the turn and
1.5-second charge. The drive solves for the remaining displacement from the
velocity at ignition and the inbound speed needed for a single final braking
burn. The target is stationary in the generated system's epoch. The pilot
matches that frame at arrival. It does not enter orbit automatically.

The warp leg lasts 3 to 5 real seconds at a constant time rate. Departure,
alignment, charge and final braking take additional time. Cyan lights on the
canopy travel upward during boost and reverse in amber during braking. The
ship settles with the destination about 2 to 3.5 degrees off the nose.

Warp is a game mechanic. Its two velocity ramps meet at a midpoint capped at
rapidity 4.2. The field covers excess distance without adding local momentum.
Manual thrust, brake or **Disengage** cancels the field and retains the ship's
current velocity. The departure checks the nearest body's clearance and can
sidestep it. There is no general collision planner for intervening bodies.

Star arrivals stop at 40 stellar radii or 0.25 AU, whichever is larger. Planet
approaches aim for four radii or two radii beyond the outer ring. **Warp home**
stops 30 M from the hole. **Jump to 12 M orbit** places you on a prograde circular
geodesic, turns gravity on and faces the hole initially. Leave the keys released
to coast in orbit. Gravity off with auto-brake on is useful for precision positioning.

**H** toggles the flight HUD. The default fighter view keeps the windshield
clear. The left arc shows commanded power and the right arc shows speed as a
fraction of light speed. The FINE percentage shows the fraction of normal
thrust available on an ordinary input. With automatic distance units the
altitude tape shows clearance in metres, kilometres or AU near local bodies.

Adaptive thrust targets 2.5 percent of local circular speed per real second
near the surface, blending back to normal over 24 body radii of clearance.
Closing speed raises the limit when stopping distance becomes critical. The
brake, sprint and autopilot retain their usual authority. The wheel changes
the underlying thrust setting.

The optional desktop cabin is a depth-tested mesh with a
separate pilot camera. Hold numpad 4 or 6 to lean sideways, 8 or 2 to raise
or lower the eye, and 5 to lean forward. Release to return to center. The
ship holds its course. The left dial reads percent of light speed and the
right reads thrust or drive demand. The center instrument shows attitude.
The right console shows altitude and braking information during local flight.
Live sky and progressive passes skip rays behind the lower dashboard.
The headset retains its head-locked HUD. Full renders omit the cabin.

The navigation scope appears below the HUD or on the right console during a transfer and
above 0.99 c in manual flight. Centre is ahead, the inner circle
is abeam and the rim is aft. White dots are nearby stars, cyan is motion and gold
is the target. Bearings use the unboosted frame. The readout shows range, phase
and commanded thrust or RCS activity.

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
- **Local gravity** in a streamed system uses one stationary body at the same
  epoch as the renderer. Planets and moons take over inside 85 percent of
  their Hill radius and remain selected to the full radius, with a minimum
  boundary of 1.1 body radii. Gravity uses a weak-field kick-drift-kick
  approximation for local maneuvers. It does not model moving ephemerides,
  multiple simultaneous attractions, surface collisions or landing.
- **With gravity at the home hole**, the ship is a unit-mass body on a timelike
  geodesic of the Kerr-Schild metric. Thrust is projected into the ship's rest space and
  changes its covariant momentum; the brake slows it toward rest relative to the hovering
  observer (fixed radius and latitude, co-rotating with the frame dragging). The HUD speed
  is the one that hovering observer measures. The ship falls, orbits, and is dragged around
  a spinning hole.
- **Kerr orbits keep their parameters.** While no force acts (no thrust, no brake) the ship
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
- **Flight HUD** (H) shows a reticle, prograde and retrograde markers,
  rolling pitch ladder, altitude and speed tapes, and heading strip.

HUD reference (B):

- **Automatic orbit** uses a local horizon when gravity is enabled and the
  ship is bound. It rejects unbound passes and surface-crossing trajectories
  around generated bodies. At the hole it estimates binding from conserved
  energy and transverse motion. With no lock the zero line disappears and
  pitch and heading use inertial axes. The gyro never rotates the ship.
  Existing saved manual reference choices are preserved.
- **Disk plane**: pitch and heading in the scene's axes; the zero line is the equatorial
  plane.
- **The hole**: as if the hole were a planet. Down is toward the hole, pitch is measured
  from the local horizon, heading clockwise from north (the spin axis), east is the
  direction of the spin. V then levels to that local horizon.

The HUD is drawn on the window only and is never part of a saved render or screenshot.
