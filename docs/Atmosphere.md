# Atmosphere

A planet's atmosphere is modelled as a separate layer over the traced radiance:
`L = T * L_background + S`, per wavelength bin. The geodesic trace gives `L_background`;
`T` (transmittance) and `S` (in-scattered sunlight) depend only on the ray's geometry inside the
air and on the atmosphere's parameters. This page describes the CPU part, the `Atmosphere`
library (`Source/Atmosphere`): the parameter model and the double-precision spectral reference
that the GPU tables are checked against.

## Planet preview

Build the `PlanetPreview` target and run it from the binary directory. The standalone
CPU tool writes a PNG without starting Vulkan. Most views are 16:9, the biome map is 2:1 and the panorama is 4:1.

```sh
PlanetPreview --seed 42 --width 1920 --phase 72 -o system.png
PlanetPreview --seed 1 --planet 2 --phase 35 -o giant.png
PlanetPreview --seed 42 --planet 0 --width 1920 --phase 72 -o ocean.png
PlanetPreview --seed 77 --width 1920 --phase 110 --desert -o desert.png
PlanetPreview --seed 77 --width 1920 --view day -o day.png
PlanetPreview --seed 77 --width 1920 --view sunset -o sunset.png
PlanetPreview --seed 63 --width 1920 --view eclipse -o eclipse.png
PlanetPreview --seed 63 --width 2560 --view panorama --sun-height 35 -o panorama.png
PlanetPreview --seed 45 --width 1920 --view corona -o corona.png
PlanetPreview --seed 77 --view moon --span 0.22 --phase 77 -o impact.png
PlanetPreview --seed 15 --view planet --longitude 12 --latitude 34 --span 0.4 -o continent.png
PlanetPreview --seed 77 --view sunset --sun-height 0.7 --air arctic -o ice.png
PlanetPreview --seed 77 --view sunset --sun-height 0.7 --air humid -o maritime.png
PlanetPreview --seed 77 --view sunset --sun-height -0.45 --air volcanic -o afterglow.png
PlanetPreview --seed 2 --view sunset --air mars -o dust.png
PlanetPreview --seed 15 --view day --air titan -o methane.png
PlanetPreview --seed 77 --view biomes --epoch-kyr 24 --warming -2 -o atlas.png
PlanetPreview --seed 77 --view day --locate glacier -o landing.png
PlanetPreview --seed 77 --view day --region glacier -o icefall.png
PlanetPreview --seed 77 --view day --region fjord --sun-height 26 -o fjord.png
PlanetPreview --seed 77 --view day --region dunes --sun-height 12 -o dunes.png
```

The seed is a solar twin's star id. The default orbit view samples one
planet from the generated system and reports its one-based orbit number.
Use `--planet 1` for the innermost planet and higher numbers for successive
orbits. Keep the number when switching views. The camera frames the first
moon when available at its relative size, independent of orbital time.
The phase is the angle from viewer to sun in degrees. The vertical span
is in planet radii (default 2.24).

`GeneratePlanets` varies disk scale, spacing, formation distance, volatile
supply, mass and exposure. It allows moonless worlds. The categories and
growth probabilities are procedural approximations. This is a sample of
systems around solar twins, with no correction for survey completeness or
stellar demographics. Gas giants, ice giants, sub-Neptunes, steam envelopes,
ice and bare rock have orbital portraits only. A generated moon can still
be viewed with `--view moon`. Temperate and arid planets support terrain
views. Add a moon's `PositionKm(seconds)` to its planet's to obtain its
position relative to the star.

The orbit report includes a surface or weather label. Airless worlds use
seeded impact basins, basalt, highlands, iron-rich terrain or frost. A
dark-rock equilibrium temperature above 1450 K at normal incidence enables
partial melting on the day side, with a gradual transition to liquid
silicate by about 1850 K. The preview compares emitted light in three
visible bands to reflected solar-twin daylight at the same orbit. A rough
liquid surface reflects the star. Low areas pool melt, with hotter
fractures through the cooling crust. On the hottest worlds, a prescribed
flow carries heat toward the evening limb. The preview uses a static
radiative cooling curve with approximate travel times and spin axes.
It does not solve magma circulation. The portrait applies a 1.24x
exposure adjustment to incandescent light only. Compare phases 35 and 125 on seed
21, orbit 1, and seed 24, orbit 2 for a cooler example.
Ice can have a fractured crust. Thick
envelopes use haze, convection, jets or vortices. These are static optical
models. Some cold envelopes have rings bounded by the fluid Roche limit
and a fraction of the Hill radius. Ring gaps affect sunlight as well as
the camera view. The orbit camera widens to include rings.

After building PlanetPreview in Release, run the following from the repo
root with a new output directory to render every orbit in selected systems.
The directory contains PNGs, an HTML index and a JSON catalogue.

```sh
python tools/planet-atlas.py build/atlas-example --seeds 4 7 21
```

`--planet 0` preserves the original third rocky body from `ReferencePlanets`.
For backward compatibility non-orbit studies and manual air and desert presets
default to that body when no orbit number is given. It is a separate reference
system. The rocky atmosphere model uses three spectral bins and single
scattering. The other portraits approximate clouds or exposed crust. All
are offline CPU previews.

### Terrain and refinement

The orbit, planet and moon cameras share body-fixed data in `Universe/BodyTerrain.h`.
The planet and moon views inspect the surface alone. Centre them with longitude
and latitude in degrees. Span is the vertical extent in the selected body's radii.
Zooming in or increasing resolution requests finer height and material tiles. Tiles
contain 65 by 65 samples. Children copy coincident parent samples and evaluate new
points from the same seeded geology. This follows the nested grids described in
[NVIDIA GPU Gems 2](https://developer.nvidia.com/gpugems/gpugems2/part-i-geometric-complexity/chapter-2-terrain-rendering-using-gpu-based-geometry).
The CPU cache is under BlackHoleTerrain in the system temporary directory by default.
Use `--cache PATH` to retain tiles elsewhere. It has no automatic eviction. It is safe
to discard between runs. Bump the format version when generation changes.

For tectonic terrain, relative plate motion at warped boundaries drives uplift;
roughness, snow and coastal materials follow height. For the airless moon, apply
impacts oldest first. A high-speed impact excavates rock, throws out ejecta, and
leaves a cavity whose walls may collapse. The rim stands above local ground;
depth is measured down from that rim. For a fresh 1 km crater the model places
the rim 36 m above the original plane and the floor 160 m below. Larger craters
can develop broad floors, broken terraces and central peaks. See the
[Lunar Sourcebook, chapter 4, table 4.1](https://www.lpi.usra.edu/publications/books/lunar_sourcebook/pdf/Chapter04.pdf#page=6)
and [NASA's superposition examples](https://science.nasa.gov/wp-content/uploads/2024/01/lro-educator-resource-kit.pdf#page=156).
The age distribution, weathering, secondary craters, ejecta rays and interrupted ledges are procedural.
The lunar fits are analogues for rocky moons, not a gravity-scaled impact solver.

### Climate and landing sites

Use `--view biomes` for an equirectangular map of blended habitats. A 256 by
128 climate grid samples level 1 of the plate terrain at every zoom. Stellar
luminosity, orbital radius and year length combine with seeded tilt cycles,
water and temperature offsets. Wind transports moisture over topography.
Each scenario tracks snow, summer melt and ice retreat over the preceding
120 thousand years. Fjords require coastal relief, water and retreating ice.
The seeded cycles are scenarios, not orbital reconstructions. See
[NASA on orbital cycles](https://science.nasa.gov/science-research/earth-science/milankovitch-orbital-cycles-and-their-role-in-earths-climate/)
and [NPS on glacial valleys](https://www.nps.gov/articles/ushapedvalleysfjordshangingvalleys.htm).

Set `--epoch-kyr` to the end of the history in thousands of years relative
to the seed epoch (-1000 to 1000). `--warming` offsets the history in kelvin
(-100 to 100) and `--water` scales surface water (0 to 2, default 1).
Use `--locate` with ocean, forest, grassland, tundra, glacier, fjord, karst,
canyon, dunes, outback, sea-ice, barren, lake, lakeshore or beach. A fixed survey checks up to 64 ordinary biome candidates
and reports the chosen latitude and longitude. A world may have no match.
Fractional levels blend neighbouring terrain resolutions. The local view adds
shorter wavelengths on an 80 m tangent grid. The original surface cameras and region studies use separate sampling
footprints. Use flight for a single perspective camera through all scales.

The 256 x 128 climate survey routes rainfall and melt across the longitude
seam to spill points. Pools that overflow after evaporation support lakes.
Sediment and glacial flour settle at different rates. Lake interiors share
a spill elevation with an approximate transition at the survey margin.
Below sea level the survey assumes ocean. Partly filled terminal lakes and
individual delta channels are still outside this model. Strong extension
lowers continental rift axes in plate cache v7.

In flight, `--locate beach` searches for shallow warm ocean beside land.
Use `--locate lakeshore` for a freshwater bank. Both aim north toward land
at bearing zero. Sand, vegetation and seabed colour use local water level.

```text
PlanetPreview --seed 77 --view flight --locate beach --altitude 0.15 --pitch 45 --bearing 50 --sun-height 40 -o beach.png
PlanetPreview --seed 77 --view flight --locate lakeshore --altitude 0.15 --pitch 45 --sun-height 19 -o bank.png
```

Past ice accumulation flows down the original terrain to marine outlets.
A body-fixed network of main valleys and smaller tributaries is indexed in
3D bins. Width and incision depend on contributing ice. The cuts fade when
unresolved. Ice history can leave inland hanging valleys and submerged
channels. This estimates maximum past accumulation, without solving sheet
velocity, isostatic rebound or sediment fill over time.

`--locate fjord` searches these channels for open water between high banks.
Zero bearing follows the channel toward its mouth. The local day study
uses a 16 m grid, the beach study an 8 m grid. Both sample the same
underlying terrain as flight. Detailed bedding and talus use the regional
rock model. The gridded surface still cannot reproduce overhangs from
the standalone cliff intersection. A failed search returns an error.

```text
PlanetPreview --seed 27 --view flight --locate fjord --altitude 9 --pitch 75 --sun-height 34 -o inlet.png
PlanetPreview --seed 27 --view day --locate fjord --sun-height 26 -o walls.png
```

Use `--season 0` through `--season 11` for twelfths of a circular orbit
starting at the northern spring equinox. Compare 0 and 6 with the same
seed and coordinates. The survey advances four seasonal cycles on the
climate grid. A wind-driven circulation transports heat, ice volume and
covered area between connected ocean cells. A single thickness category
exchanges latent heat with a 5 to 20 m mixed layer. New ice spreads over
open water. Stretching currents open leads and leave thicker floes behind.
Daily sunlight controls the cooling effect of ice reflectance, including
polar night. Land snow responds to seasonal melt. Perennial vegetation
and glacial history use the longer climate record.

The model uses approximate transport, insulation and melt coefficients.
Fine fractures are procedural and follow the survey current. Individual
floes are not tracked. At footprints of 42 km and above the renderer
uses the survey concentration directly. To compare the northern ice
margin use the same command with `--season 0` and `--season 6`. Keep the
camera fixed when trying `--warming -6` and `--warming 6`.

```
PlanetPreview --view flight --seed 77 --latitude 57 --longitude -70 --altitude 850 --pitch 80 --sun-height 19 --season 6 --width 960 -o margin.png
```

### Orbital descent

```sh
PlanetPreview --seed 77 --view flight --locate forest --width 800 --altitude 4500 --pitch 72 --end-altitude 0.002 --end-pitch -3 --frames 10 -o descent
PlanetPreview --seed 77 --view flight --locate forest --altitude 0.04 --pitch 22 --bearing 90 -o canopy.png
```

Flight uses automatic terrain. Select a landing site by coordinate or biome.
Altitude is kilometres above the sampled ground or sea, from 0.001 to
100000 (default 1). Pitch is degrees below horizontal (-90 to 90, default 45)
and bearing is degrees clockwise from north (default 0). Sun height sets
local illumination. One frame writes the given PNG. For multiple frames
the output is a prefix followed by a zero-based five-digit index, for example
`descent-00000.png`. Altitude changes logarithmically towards the end altitude
(default 0.002) and pitch changes linearly towards the end pitch (default
unchanged). The camera stays over the same coordinates.

The CPU rasterizer uses double precision body coordinates, a common depth
buffer and concentric terrain rings with fractional tile refinement.
Trees have body-fixed candidate cells, jittered positions and identities
derived from the planet seed. Revisiting a site regenerates the same trunks
and crown meshes without saving a forest database. Local temperature,
moisture, ice, slope and biome determine survival. Climate edits can change
survival and species. Distant crowns shrink into the habitat colour between
850 and 1800 metres. The shadows approximate crowns with spheres. Clouds
and aerial perspective are simplified in this mode. The camera can enter
a crown and does not have collision avoidance. This is an offline sequence
renderer, separate from the interactive Vulkan application.

For a progressive CPU flight add `--stream-tiles 128` to a multi-frame
command. The range is 64 to 4096. Without this option, each sample waits
for the requested level. Streaming starts after climate and site selection.
Levels 0 and 1 and a 3 by 3 neighbourhood around the landing tile with its
ancestors stay resident. Two workers refine visible areas up to 32 outstanding
requests. Completed tiles are published between frames. Each starts at
its parent's height and blends to its own samples over four frame steps.
Shared edges follow the younger tile. Exposed edges transition into the
coarser surface over four grid cells. Missing detail falls back to an
ancestor. Early frames can look coarse and worker timing affects the
sequence, especially during a short descent.

The budget counts resident tiles plus pending loads. Each terrain payload
uses 65 x 65 x 12 bytes. The limit excludes address metadata, climate,
site selection, geometry and disk cache. The log includes pinned tiles in
residency and counts completed but unpublished loads as pending.

Flight reuses a stand of trees across a fixed-site sequence. Spruce,
broadleaf and acacia each have 16 shared branch prototypes. Projected
bough size controls refinement into shoots and leaf clusters. A frustum
test skips off-screen boughs. Foliage uses depth-tested cutouts. The
CPU reference draws disjoint row bands in the camera and shadow buffers,
preserving tree order within each band. Vulkan keeps the same tree layout
but adds a geometric level of detail. Resolved stems use tapered 12-sided
sections with bark furrows. Root flares grow in as the trunk radius spans
2 to 5 pixels. Each large leaf cluster transitions to a twig with eight
curved blades. The transition starts at a seeded projected radius of
2.1 to 3.7 pixels and spans another 1.4 pixels. Smaller clusters retain
the cutouts. The CPU reference uses the simpler strips and cutouts at
all distances. Vulkan uses a broad crown-height map plus a 128 m
light-space map of branch segments and masked leaf sprays. Both include
off-camera trees. Nine-tap filtering blends the two projections from
46 to 62 m along the larger light-space axis. Individual blades and
root flares are not modelled in these shadow maps.

Flight and the globe use low clouds at 2.7 km and a thinner, sheared
cirrus approximation at 8.6 km. Both cast shadows from their respective
heights. Vulkan flight computes the shell intersections, coverage,
cloud shadows and the 24-sample atmospheric density integral on the GPU.
Its noise uses the same gradient table as the CPU reference, with fp32
interpolation. These are shells. Local day and sunset studies use a separate
volumetric slab from 1.6 to about 2.5 km and an angular cirrus overlay.

Regional desert shading and relief share a sand cover estimate. Finite
inclined sedimentary beds fade beneath sand and below pixel resolution.
Local dunes use a wind-oriented field with asymmetric slopes.

Flight defaults to `--raster auto`. It tries an offscreen Vulkan 1.3
graphics queue and falls back to CPU rasterization on initialization
failure. Use `--raster vulkan` to require hardware rasterization or
`--raster cpu` for the software reference. Run the executable by path
so it can locate the staged Planet shaders beside it. Each flight reuses
the pipeline, terrain strip indices and render targets across frames.
The CPU still generates terrain vertices, selects tree detail and prepares
instances. It reads back depth, material, water and lighting for
final shading, including ocean detail, atmospheric colour and tone mapping. With Vulkan the vegetation timing includes setup and
instance preparation. Terrain time includes the combined Vulkan draw and
transfers, also reported separately. Count that time only once. The comparison script accepts the
same `--raster` choices and records the selected backend in its log.

Terrain rings skip directions
outside the projected viewing cone and the colour pass samples finer
terrain independently. Per-frame timings cover terrain, vegetation and
shading. They exclude climate setup and PNG output. New tile counts are
cumulative for the process.

Run `python tools/planet-comparisons.py build/reference --sites orbit pole canopy --repeat 3`
from the root after a Release build. Choose a new output directory.
The script records the executable hash, exact camera arguments, timing
and stdout in `runs.jsonl`. Use `--cache` with a new directory to measure
cold starts. Site names label fixed coordinates and may cease to describe
the local biome after generator changes.

### Surface views

Use `--air` with clear (default), arctic (252 K), humid (303 K, 91% relative
humidity), volcanic (stratospheric sulfate), mars (dusty CO2) or titan (nitrogen,
methane and tholin haze). These are compositions applied to generated bodies.
Set the geometric solar elevation in degrees with `--sun-height`. A negative
elevation gives twilight. These are still frames, so sunrise and sunset at the
same angle and with the same weather have identical illumination.

Day and sunset integrate 40 spectral samples before converting through the CIE
observer to linear sRGB. Each render builds a sky table at 112 elevations and
36 relative azimuths. The direct beam passes through a spherical atmosphere.
A plane-parallel two-stream approximation supplies the diffuse field. Exposure
adjusts to the sky, so these PNGs cannot be used for radiometric comparisons.
The model includes ozone absorption but omits refraction. See
[Lee et al. on twilight spectra](https://opg.optica.org/ao/abstract.cfm?URI=ao-50-28-F162)
and [Haber et al. on twilight simulation](https://graphics.tu-bs.de/upload/people/magnor/publications/tog05.pdf).

The lower clouds use a 3D density grid. A sweep along the solar direction stores
light attenuation, then each camera ray integrates opacity and illumination.
The upper cirrus deck uses a projected texture. The sky table supplies lighting
at 2 and 8 km, including attenuation between the cloud and camera. The cloud
density, phase response and ambient fill are approximate. Mars, Titan and dune
views omit these clouds. The orbit camera still uses its own thin cloud mask.

Day, sunset and eclipse default to `--region auto`. The local patch samples
the same world as the globe at `--latitude` and `--longitude`. Clear air
automatically changes to humid or arctic in warm wet or cold climates.

Explicit `--region` values bypass climate placement for inspection. Choose
coast, fjord, karst, outback, canyon, dunes, mars or glacier. These use a
1025 by 1025 diamond-square field with regional carving. Thermal relaxation
uses 26 passes, four for sand and none for fractured ice. The glacier integrates
accumulation and melt along a valley. Changes in slope and width, lateral
shear and an upstream strain history control displaced crevasses and blocks.
This is a steady flow approximation. See the
[review of glacier fracture](https://agupubs.onlinelibrary.wiley.com/doi/10.1029/2021RG000743).

The day, sunset and eclipse previews project individual stones, spruce, broadleaf and dryland tree
silhouettes with depth and ground shadows. Slope, climate and surface type
control cover. Placements are local to the preview patch. Runoff goes to the
steepest downhill neighbour. Steeper slopes and loose material increase the
sediment load, which settles in slower reaches. Suspended fines from ice,
mineral sediment and salinity affect the water tint. The showcase canyon has
a perennial upstream inflow. The showcase fjord assumes glacial flour and
the karst basin assumes fresh water. These are colour approximations.

The fjord camera intersects a continuous rock surface. A folded coordinate in
world space determines the bedding independently of the slope. Weak beds recess
most where joints intersect them. A local estimate of lost material controls
the debris apron. Loose blocks are shaded detail, with grass confined to shallow
ledges. This does not simulate rockfall or track individual stones.

The eclipse view selects the smallest apparent moon capable of covering the star
and centres it on the sun. The corona view frames the same event through
a narrower field of view. Seed 45 has a second moon just large enough to cover
the disc. Seed 77 has a much larger shadow and can be nearly dark.

Use `--view panorama` for 360 degrees of azimuth over open water. The image
covers elevations from -22.5 to +67.5 degrees. The sun defaults to 35 degrees.
Seed 63 shows the illuminated atmosphere around the shadow. The calculation
uses spherical light paths, spectral extinction and the visible fraction of
the solar disc at each sample. To estimate second-order scattering, integrate
first-order light over the sphere at points above the observer, then reuse
those angular averages at matching heights along the viewing rays. This
approximation neglects horizontal changes in the indirect field. One exposure
applies to every azimuth. See the [eclipse sky radiance model](https://pubmed.ncbi.nlm.nih.gov/20174395/).

The fraction of visible sunlight uses
the overlapping areas of two discs at each scattering sample. The relative radial
corona profile integrates the [Allen-Baumbach density model](https://descanso.jpl.nasa.gov/monograph/series14/08_App_4A.pdf#page=7)
with point-source Thomson scattering. Streamers and prominences remain procedural.
Absolute brightness, cloud lighting and the diffuse light inside the shadow are
approximate. The local cameras are independent of orbital time.

## Parameter model

`AtmosphereDesc` holds physical inputs (kilometres, pascals, kelvins):

- planet radius and surface gravity, ground albedo;
- surface pressure and temperature, a piecewise-linear temperature profile (layers of lapse
  rate), the dry gas mole fractions (N2, O2, CO2, Ar, H2, He, CH4) and the relative humidity;
- ozone and NO2 columns in Dobson units (Gaussian layer, or exponential for NO2) and an
  artistic extra absorber (optical depth at 680 / 550 / 440 nm);
- two aerosol layers (`AerosolKind`, vertical optical depth at 550 nm, scale height or an
  elevated layer, Angstrom exponent).

`DeriveAtmosphere` turns it into an `AtmoMedium`: 40 wavelengths from 380 to 770 nm (10 nm),
each species as per-wavelength coefficients (1/km) times an altitude profile.

- **Density.** Hydrostatic balance `dP/dh = -rho g(h)`, ideal gas, `g(h) = g0 (R / (R + h))^2`,
  integrated over the temperature layers (Gauss-Legendre, split at layer bases). The table holds
  `ln(N(h) / N(0))`; water vapour from the humidity enters the mean molar mass.
- **Rayleigh.** Per gas `sigma = 24 pi^3 / (lambda^4 N_s^2) ((n^2 - 1) / (n^2 + 2))^2 F_King`
  (Bodhaine et al. 1999), mixed by mole fraction: CO2 scatters about 2.6 times air per molecule,
  H2 about 0.23, He 0.014. The mixture's depolarisation sets the phase function.
- **Absorbers.** Chappuis ozone and NO2 cross-sections (approximate anchor tables, about 10 to
  15 percent) times the column over a profile whose integral is the column exactly.
- **Aerosols.** `tau(lambda) = aod550 (lambda / 550)^-angstrom`, single-scattering albedo and
  asymmetry by kind and wavelength (Cornette-Shanks phase). Humidity swells the scattering by
  `(1 - RH)^-gamma` while the dry core's absorption stays; `gamma` per kind is derived from
  kappa-Koehler growth at 80 percent. Visibility is Koschmieder, `3.912 / sigma_ext(550 nm)`.

Presets: Earth (clear, summer haze, after an eruption, wildfire smoke; the US Standard
Atmosphere 1976 layers), Mars, Titan, Venus above the clouds, an ice giant, thin cold CO2.
Thick atmospheres (Titan, Venus) are beyond what the planned isotropic multiple-scattering
estimate handles well.

## Spectral reference

`AtmoReference.h`: `OpticalDepth` (adaptive Gauss-Legendre in double, split at kinks),
`IntegrateView` (`S = integral T(0, s) q(s) ds` for any source `q`), `SingleScatter` (sunlight
with the planet's shadow and a Lambert ground), `SunTransmittance`. `AtmoMonteCarlo.h`:
`MonteCarloRadiance` (all orders by delta tracking with next-event estimation) and
`TraceSunPhotons` (where the incident sunlight ends up: escaped, ground, medium). Both run on
the thread pool and depend only on seed and path count.

`BinReduce.h` reduces the 40-bin medium to three bins (680, 550, 440 nm) with effective
coefficients that keep each band's mean column transmittance, fits a bin-to-sRGB matrix and
reports the luminance and u'v' error against the spectral reference. See the tests
(`Tests/TestAtmosphereReference.cpp`, `Tests/TestAtmosphereDerive.cpp`) for the checks. The
reduction error per preset (`AtmoReduction.ThreeBinErrorPerPreset`) takes many minutes on the
CPU, so it runs only with `BHR_ATMO_V12=1` and prints its numbers; no limit is asserted yet.
