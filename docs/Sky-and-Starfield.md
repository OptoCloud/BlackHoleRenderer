# Sky and starfield

Every ray that escapes the hole picks up the sky in the direction it leaves in. The sky
can be a procedural galaxy computed per ray, a texture (a cubemap built from a file or
baked from the procedural sky), or the opt-in physical starfield. A nearby sun and a
companion star can be added on top.

## Choosing the sky source

**Procedural sky** checkbox (Adjustments, Sky page; also main menu, OPTIONS; at launch
`BHR_SKY=procedural` or `BHR_SKY=texture`):

- **On** (the desktop default): the sky is evaluated per ray from the shared sky model.
  Unlimited resolution: stars stay points under any magnification by lensing.
- **Off**: the sky is sampled from a cubemap: a loaded file, or the bake of the
  procedural sky (8192 x 8192 per face, with mipmaps). Cheaper per ray. VR uses this by
  default unless `BHR_SKY` is set.

The sun, the night-sky look sliders and the physical starfield only work with the
procedural sky on.

## Sky textures

Sky page, **Layout**:

| Layout | Input |
|---|---|
| Procedural | No file. "Regenerate" rebuilds the baked cubemap. |
| Equirectangular | One panorama (`.hdr`, `.jpg`, `.png`, `.exr`), converted to a cubemap on the GPU (8192 per face). |
| 6-Face Cubemap | Six images, +X (right), -X (left), +Y (up), -Y (down), +Z (front), -Z (back). Kept at their own resolution. |
| Merged Cubemap | One image holding all six faces; the layout is detected from the aspect ratio: cross 4:3 or 3:4, strip 6:1 or 1:6, grid 3:2 or 2:3. |

Each file layout has a path field, Browse..., Load and a Recent list. Loading a texture
switches "Procedural sky" off. If loading fails the error is shown and the renderer falls
back to the procedural sky. The chosen layout and paths are saved in scenario files.

## The procedural sky

The model lives in one file, `Shaders/FlatSpace/SkyModel.hlsli`, written in the common
subset of HLSL and C++: the GPU shaders and the CPU tools (`Source/Sky/SkyModel.h`)
compile the same code. It paints a galaxy: the glow of the disk and bulge, dust lanes,
emission nebulae and other galaxies, and a procedural star field.

Sky page, "Procedural sky look":

| Setting | Range | Default | Meaning |
|---|---|---|---|
| Night-sky exposure (EV) | -30..4 stops | -22 | Brightness of stars, glow and nebulae relative to the sun and the disk. **Realistic (-22)**: the Sun outshines a bright star about 5e10 times, so next to a correctly exposed disk the stars vanish, as in real photographs. **Cinematic (0)**: everything visible at once. |
| Star brightness | 0..4 | 1 | |
| Galaxy glow | 0..4 | 1 | |
| Dust depth | 0..3 | 1 | Dust optical depth. 0 = no dust lanes. |
| Nebulae + galaxies | 0..4 | 1 | |

`BHR_SKYEV` (-40..10) sets the night-sky exposure at launch.

## Physical starfield (opt-in)

Sky page, "Physical starfield", checkbox **Physical starfield (replaces the procedural
sky)**. Off by default; needs the procedural sky on. Code:
`Shaders/FlatSpace/Starfield.hlsli`.

Every point of light is a star at a position in space:

- The population is the local stellar luminosity function in 14 bands, from red dwarfs
  (0.0016 Lsun) to O stars and supergiants (1e5 Lsun), about 0.1 stars per cubic parsec
  in all. Each band has a temperature (main sequence, with a share of cool giants in the
  luminous bands); radii follow from luminosity and temperature.
- Each band lives in its own hashed 3D grid. A ray walks the cells out to the **Draw
  reach**: those stars are drawn one by one at their true distance and brightness, with
  parallax. Beyond that reach the band's stars are summed along the ray into a smooth
  glow, so the Milky Way band is the light of the disk's own stars, not a texture.
- The density follows a model galaxy (exponential thin and thick disk, a bulge). The
  hole starts where the Sun is, 8.2 kpc from the centre and 20 pc above the plane, in the
  same galactic frame as the procedural sky.
- Dust: an exponential layer (100 pc scale height) with 3D noise, about 1 magnitude per
  kpc in V in the plane, dimming and reddening by real distance.
- Brightness is physical at the realistic night-sky exposure (-22); the exposure slider
  scales it.
- Distances in parsecs come from the hole's mass ("Hole mass log10(M/Msun)" on the
  Objects page).

| Setting | Range | Default | Meaning |
|---|---|---|---|
| Seed | integer | 1 | Which field. |
| Starfield glow | 0..4 | 1 | The summed light of the stars too far to draw one by one. |
| Starfield dust | 0..4 | 1 | Dust optical depth multiplier. |
| Draw reach | 1..8 cells | 6 | How far stars are drawn individually. Higher = more individual stars, slower. |
| Position (pc) | | 0, 0, 0 | Where the hole sits in the field. Move it to travel between the stars. |

All of these are scene parameters (`skyStarfield`, `starfieldSeed`, ... in timeline and
scenario files), so they can be animated. With the starfield on, the far "sky only"
distance tier is not used, because that pass reads the baked cubemap, which holds only
the procedural sky.

## Nearby sun

Objects page, "Nearby sun". A star close enough to show a disc, placed as a direction in
the sky (not a body in the scene). It is lensed as an extended source: arcs and rings of
the same surface brightness. Needs the procedural sky.

| Setting | Range | Default |
|---|---|---|
| Sun brightness | off, 1..20000 (relative to scene white) | off; 600 when enabled |
| Sun azimuth / elevation | -180..180 / -89..89 deg | 158 / -4 |
| Sun diameter | 0.02..20 deg | 0.53 (the Sun from Earth) |
| Sun temperature | 2300..40000 K | 5772 |

Dragging the brightness to the left end removes the sun. `BHR_SUN=az,el,diameterDeg`
enables it at launch.

## Companion star

Objects page, "Companion star". A star as a real body at a position near the hole: rays
hit it as a sphere, so it can pass in front of or behind the hole and be lensed.

| Setting | Range | Default |
|---|---|---|
| Star brightness | off, 1..20000 | off; 400 when enabled |
| Hole mass log10(M/Msun) | 5..10 | 6.6 (about Sgr A*) |
| Star radius | 0.1..1000 Rsun | 8 |
| Star temperature | 2300..40000 K | 15000 |
| Star distance (M) | from the tidal disruption radius (or the ISCO, if larger) | 60 |
| Star azimuth / elevation | -180..180 / -89..89 deg | 174 / -15 |

The hole's mass in solar masses sets the physical scale: how large a star is in units of
M and where tides destroy it. `BHR_STAR=distanceM,azDeg,elDeg,radiusRsun` enables it at
launch.

## SkyPreview tool

`SkyPreview` renders the shared sky model (procedural stars included) on the CPU straight
to PNG, for quick look-development without booting the renderer:

```
SkyPreview [outPrefix] [yawDeg] [pitchDeg] [vfovDeg] [exposureEV] [footprintPx] [allskyWidth=16384]
```

It writes `<outPrefix>_view.png` (a perspective frame; yaw 0, pitch 0 looks along -X, the
default orbit view) and `<outPrefix>_allsky.png` (an all-sky equirectangular overview).
Defaults: prefix `sky_preview`, vertical FOV 60 degrees, exposure 0.
`SKYPREVIEW_SUN="azDeg,elDeg,diameterDeg[,tempK]"` adds the nearby sun. It does not
render the physical starfield.

`Source/Sky/SkyGenCore` also holds a star catalog generator (a magnitude-limited
galactic population, dimmed and reddened by the same dust as the sky model). It feeds a
legacy star-splat pass of the cubemap bake (`StarGen.hlsl`) that is switched off in the
code (`kSplatCatalogStars`), since the sky model already contains the procedural stars;
it is kept for comparison and covered by the `SkyGen` tests.
