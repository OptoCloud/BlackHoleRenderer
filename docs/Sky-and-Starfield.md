# Sky and starfield

Every ray that escapes the hole picks up the sky in the direction it leaves in. The sky
is either the generated sky, the physical starfield computed per ray, or a texture (a
cubemap built from a file). A nearby sun and a companion star can be added on top. The
old procedural sky is deprecated and no longer drawn (see below).

## Choosing the sky source

**Generated sky (physical starfield)** checkbox (Adjustments, Sky page; also the main
menu's OPTIONS page, "Generated sky (off: cubemap texture)"; at launch `BHR_SKY=procedural`
or `BHR_SKY=texture`; the names are historical):

- **On** (the desktop default): the sky is the physical starfield, evaluated per ray.
  Unlimited resolution: stars stay points under any magnification by lensing.
- **Off**: the sky is sampled from a cubemap loaded from a file. VR uses a baked cubemap
  of the deprecated procedural sky by default, unless `BHR_SKY` is set, because the
  per-ray stars cost too much there.

The sun, the night-sky exposure and the physical starfield only work with the generated sky
on. The switch is a scene parameter (`skyProcedural`), so scenario and timeline files carry
it; presets keep the current one.

## Sky textures

Sky page, **Layout**:

| Layout | Input |
|---|---|
| Generated (physical stars) | No file: the starfield, generated as you go. |
| Equirectangular | One panorama (`.hdr`, `.jpg`, `.png`, `.exr`), converted to a cubemap on the GPU (8192 per face). |
| 6-Face Cubemap | Six images: +X (right), -X (left), +Y (up), -Y (down), +Z (front), -Z (back). Each has its own path field and "..." picker; Load needs all six. The faces must be square and all the same size; they keep their own resolution. |
| Merged Cubemap | One image holding all six faces; the layout is detected from the aspect ratio: cross 4:3 or 3:4, strip 6:1 or 1:6, grid 3:2 or 2:3. |

The single-file layouts have a Path field, Browse... (loads the picked file at once),
Load and a Recent list. Loading a texture switches the generated sky off. If loading
fails the error is shown and the renderer falls back to the generated sky. The chosen
layout and paths are saved in scenario files.

## The procedural sky (deprecated)

`Shaders/FlatSpace/SkyModel.hlsli` (a galaxy painted from noise, with nebulae and a
procedural star field) is no longer drawn by the renderer: the physical starfield replaced
it. The file stays because the starfield shares its hash, noise and galactic frame, and
the CPU tools and VR's baked cubemap still use it. Its sliders (star brightness, galaxy
glow, dust depth, nebulae) are gone from the Sky page; old scenario files that set them
load without effect. Without VR the cubemap is a 16 x 16 stub, so there is no start-up bake.

Sky page, "Generated sky":

| Setting | Range | Default | Meaning |
|---|---|---|---|
| Night-sky exposure (EV) | -30..4 stops | -22 | Brightness of the stars relative to the sun and the disk. **Realistic (-22)**: the Sun outshines a bright star about 5e10 times, so with the disk or sun correctly exposed the stars vanish, as in real photos from space. **Cinematic (0)**: everything visible at once. |

`BHR_SKYEV` (-40..10) sets the night-sky exposure at launch.

## Physical starfield

Sky page, "Physical starfield". It is the generated sky: always on while the generated sky
is. Code: `Shaders/FlatSpace/Starfield.hlsli`.

Every point of light is a star at a position in space:

- The population is the local stellar luminosity function in 14 bands, from red dwarfs
  (0.0016 Lsun) to O stars and supergiants (1e5 Lsun), about 0.1 stars per cubic parsec
  in all. Each band has a temperature (main sequence, with a share of cool giants in the
  luminous bands); radii follow from luminosity and temperature.
- Each band lives in its own hashed 3D grid. A ray walks the cells out to the **Draw
  reach**: those stars are drawn one by one at their true distance and brightness, with
  parallax. Beyond that reach the band's stars are summed along the ray into a smooth
  glow, so the Milky Way band is the light of the disk's own stars, not a texture. The
  glow carries exactly the mean light of the stars it replaces (their spread in luminosity
  and the share of giants included), so moving the reach moves light between stars and
  glow without changing the total.
- Each band's reach is also cut to the distance at which its brightest star would fall
  below about 1e-3 of display white in a pixel (`kStarVisibleRadiance` in
  `BlackHoleParams.h`, scaled by the night-sky exposure; a magnified or finer pixel draws
  farther). At the realistic exposure (-22) almost every star is then glow, and the walk
  through the grid is skipped, which saves about a quarter of the starfield's GPU time per
  ray. Stars culled this way are still in the glow. Each band's draw distance uses its
  brightest shifted member, so a fast camera can see individual stars farther ahead.
  Behind it the distance shrinks. Once even the hottest star is past the visible
  spectrum's Wien cutoff, the renderer skips the starfield and dust march.
- Past the reach, as many of the far stars as a fine direction lattice can hold are drawn as
  points (each at a distance drawn from where they lie along the ray), the rest are glow. How
  many a lattice cell carries depends on where the camera is, so a star there fades in and
  out over a range of camera positions instead of switching on at full brightness; the
  expected light is unchanged.
- The density follows a model galaxy (exponential thin and thick disk, a bulge). The
  hole starts where the Sun is, 8.2 kpc from the centre and 20 pc above the plane, in the
  same galactic frame as the procedural sky.
- Dust: an exponential layer (100 pc scale height) with 3D noise, about 1 magnitude per
  kpc in V in the plane, dimming and reddening by real distance.
- Brightness is physical at the realistic night-sky exposure (-22); the exposure slider
  scales it.
- In the final render the stars are evaluated once per pixel through the lens map, each
  integrated over the pixel, so a star keeps its brightness as it moves across pixels (no
  strobing in sequences) and lensing magnifies it by exactly the point-source factor. A star
  one to two pixels across fades into its disc. See
  [Physics](Physics.md#sky) ("Stars through the lens map"). The preview and VR still draw
  each star per ray.
- Distances in parsecs come from the hole's mass ("Hole mass log10(M/Msun)" on the
  Objects page).

| Setting | Range | Default | Meaning |
|---|---|---|---|
| Seed | integer | 1 | Which field. |
| Starfield glow | 0..4 | 1 | The summed light of the stars too far to draw one by one. |
| Starfield dust | 0..4 | 1 | Dust optical depth multiplier. |
| Draw reach | 1..8 cells | 6 | How far stars are drawn individually (at most; see the visibility cut above). Higher = more individual stars, slower. |
| Position (pc) | -20000..20000 each | 0, 0, 0 | Where the hole sits in the field. Move it to travel between the stars. |

Stars within 30 pc of the camera are not the hashed ones above: they are generated by
`Source/Universe/Generator.cpp` (the same seeded generator that places galaxies), so each
is a real object with an id, a position, a luminosity and a temperature, and parallax is
exact as the camera moves. They are streamed to the GPU binned by direction
(`Source/Universe/NearStars.h`); inside that radius the hashed stars are skipped, so each
star is drawn once. The Flight panel's "Systems and warp" lists the 8 closest, with [Warp autopilot and Jump](Flight-Mode.md#interstellar-navigation)
controls. `BHR_NO_NEAR_STARS=1` turns the generated near stars off.

A fast camera sees the sky aberrated and Doppler shifted. The traced views do it through
the camera's tetrad; the far "sky only" pass applies special-relativistic aberration, the
frequency ratio and a footprint that grows with it (`Shaders/FlatSpace/SkyAberration.hlsli`,
stable to a Lorentz factor of 1e12). The frequency ratio shifts each star's temperature
before its light is added to the pixel. The physical radius stays fixed. The unresolved
glow uses the same shift, averaging over the main sequence and giants separately.
Dust opacity scales inversely with emitted wavelength, an approximation outside the
visible band.

All of these are scene parameters (`starfieldSeed`,
`starfieldGlowGain`, `starfieldDustGain`, `starfieldReach`, `starfieldPcX/Y/Z` in
timeline and scenario files), so they can be animated (see [Timeline](Timeline.md)).
`skyStarfield` is still written and read but ignored: the generated sky is always the
starfield. A v1.0.0 timeline or scenario saved with it `false` (the old flat procedural sky)
therefore loads with a different sky; the log says so (`skyStarfield=false`). Timeline
`version` and scenario `scenario` are 2 from the build that dropped the switch (v1.0.0 wrote 1);
both versions load the same way.

## Nearby sun

Objects page, "Nearby sun". A star close enough to show a disc, placed as a direction in
the sky (not a body in the scene). It is lensed as an extended source: arcs and rings of
the same surface brightness. Needs the generated sky (the controls are disabled
without it).

| Setting | Range | Default |
|---|---|---|
| Sun brightness | off, 1..20000 (disc brightness relative to scene white) | off; 600 when enabled |
| Sun azimuth / Sun elevation | -180..180 / -89..89 deg | 158 / -4 |
| Sun diameter | 0.02..20 deg | 0.53 (the Sun from Earth) |
| Sun temperature (K) | 2300..40000 | 5772 |

Dragging the brightness to the left end removes the sun. `BHR_SUN=az,el,diameterDeg`
enables it at launch.

## Companion star

Objects page, "Companion star (a body near the hole)". A star as a real body at a
position near the hole: rays hit it as a sphere, so it can pass in front of or behind the
hole and be lensed.

| Setting | Range | Default |
|---|---|---|
| Star brightness | off, 1..20000 | off; 400 when enabled |
| Hole mass log10(M/Msun) | 5..10 | 6.6 (about Sgr A*; 9.8 = M87*) |
| Star radius (Rsun) | 0.1..1000 | 8 |
| Star temperature (K) | 2300..40000 | 15000 |
| Star distance (M) | from the tidal disruption radius (or the ISCO, if larger) | 60 |
| Star azimuth / Star elevation | -180..180 / -89..89 deg | 174 / -15 |

The hole's mass in solar masses sets the physical scale: how large a star is in units of
M and where tides destroy it (a readout shows both). It also sets the starfield's
distances and the physical units of the flight HUD. `BHR_STAR=distanceM,azDeg,elDeg,radiusRsun`
enables the star at launch.

## SkyPreview tool

`SkyPreview` renders the shared sky model (procedural stars included) on the CPU straight
to files, for quick look development without starting the renderer:

```
SkyPreview [outPrefix] [yawDeg] [pitchDeg] [vfovDeg] [exposureEV] [footprintPx] [allskyWidth]
```

| Argument | Default | Meaning |
|---|---|---|
| `outPrefix` | `sky_preview` | Output file prefix. |
| `yawDeg`, `pitchDeg` | 0, 0 | View direction; 0, 0 looks along -X (the default orbit view). |
| `vfovDeg` | 60 | Vertical field of view of the view image. |
| `exposureEV` | 0 | Display exposure in stops (ACES tone map, gamma 2.2). |
| `footprintPx` | 0.5 | Star footprint radius in pixels (0.25 matches one of the renderer's four sub-samples). |
| `allskyWidth` | 16384 | Width of the all-sky image (height is half); at least 64. |

`SkyPreview --help` prints this list. A value that is not a number is an error.

It writes `<outPrefix>_view.png` (a 1920 x 1080 perspective frame), `<outPrefix>_view.f32`
(the same frame as raw linear float RGB, for measuring), and `<outPrefix>_allsky.png` (an
equirectangular all-sky overview in the galactic frame). The sky look gains are all 1,
which matches the cinematic night-sky exposure (0).
`SKYPREVIEW_SUN="azDeg,elDeg,diameterDeg[,tempK]"` adds the nearby sun. It does not
render the physical starfield.

`Source/Sky/SkyGenCore` also holds a star catalog generator (a magnitude-limited
galactic population, dimmed and reddened by the same dust as the sky model), covered by
the `SkyGen` tests. The cubemap bake has a star-splat pass for it (`StarGen.hlsl`) that
is switched off (`kSplatCatalogStars` in `Source/FlatSpace/SkyRenderer.h`), since the
sky model already contains the procedural stars.
