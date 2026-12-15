# Physics

This page describes the physics the renderer actually implements: the spacetime, how camera rays are built and traced, when a ray stops, and how the disk, the companion star, the scene object and the sky are shaded. File names are relative to the repository root. Where something differs from what the textbooks would lead you to expect, see the notes at the end.

There is no Boyer-Lindquist coordinate system or Carter-constant integrator here.

For how these pieces fit into the frame, see [Architecture](Architecture.md). For how they are checked, see [Testing](Testing.md).

## Conventions

- Geometric units, `G = c = 1`. Lengths are in units of the hole's mass `M` (the scene's world unit is `M / mass`, with `mass = 1` by default).
- Signature `(-,+,+,+)`, `eta = diag(-1, 1, 1, 1)`, index order `(t, x, y, z)`.
- Spin `a` is signed with `|a| <= M`; the spin axis is `+z` and the equatorial plane is `z = 0`. The app clamps `|a|` to `0.998 M` (`Source/App/Timeline.h` documents the same UI limit).
- There is no Boyer-Lindquist chart and no polar-axis seam: everything is Cartesian.

## Spacetime: ingoing Cartesian Kerr-Schild

The time coordinate `t` is ingoing Kerr-Schild time. It differs from Boyer-Lindquist time by a function of `r` alone (`t_BL = t_KS - F(r)`), so the conserved `p_t` (the photon energy at infinity) is the same in both charts.

Implemented twice from one derivation: `Source/Physics/KerrSchild.h` (CPU, templated on `float` / `double`) and `Shaders/BlackHole/KerrSchildKS.hlsl` (GPU).

The Kerr radius `r` is the larger positive root of

```
r^4 - (rho^2 - a^2) r^2 - a^2 z^2 = 0,        rho^2 = x^2 + y^2 + z^2
r^2 = 1/2 [ (rho^2 - a^2) + sqrt((rho^2 - a^2)^2 + 4 a^2 z^2) ]
```

Inside the ring radius (`rho^2 < a^2`) the code switches to the conjugate form `r^2 = 2 a^2 z^2 / (S - A)` to avoid cancellation.

With

```
f     = 2 M r^3 / (r^4 + a^2 z^2)
l_mu  = ( 1, (r x + a y)/(r^2 + a^2), (r y - a x)/(r^2 + a^2), z/r )
l^mu  = (-1, same spatial components )
```

the metric and its inverse are closed form (never inverted numerically):

```
g_{mu nu} = eta_{mu nu} + f l_mu l_nu
g^{mu nu} = eta^{mu nu} - f l^mu l^nu
```

Outer horizon: `r_+ = M + sqrt(M^2 - a^2)` (`BlackHoleParams::OuterHorizon`).

The spatial derivatives `d f / d x^i` and `d l^mu / d x^i` are analytic, by the chain rule through `r(x, y, z)` with

```
dr/dx = x r / D,   dr/dy = y r / D,   dr/dz = z (r^2 + a^2) / (r D),   D = 2 r^2 - (rho^2 - a^2)
```

(`EvalKSDeriv` in `KerrSchildKS.hlsl`, `InverseMetricDerivs` in `KerrSchild.h`; the CPU header also has a finite-difference version used as a test oracle).

Precision detail: DXC lowers `sqrt(double)` through single precision, so the fp64 shaders use `SqrtKS`, which rescales the argument by an exact power of 4, takes a float seed and refines it with two Newton steps in double.

## Geodesics: covariant-momentum Hamiltonian

`Shaders/BlackHole/GeodesicKS.hlsl` (GPU) and `Source/Physics/Geodesic.h` (CPU) integrate null geodesics as a first-order Hamiltonian system in the covariant momentum `p_mu`:

```
H = 1/2 g^{mu nu} p_mu p_nu = 1/2 ( eta^{mu nu} p_mu p_nu - f (l.p)^2 ),   l.p = l^mu p_mu
dx^mu / dlambda =  g^{mu nu} p_nu         = eta^{mu nu} p_nu - f l^mu (l.p)
dp_mu / dlambda = -1/2 (d_mu g^{ab}) p_a p_b
```

Written out for Kerr-Schild:

```
dp_t / dlambda = 0                                          (stationary)
dp_i / dlambda = 1/2 (d_i f) (l.p)^2 + f (l.p) (d_i l^mu) p_mu
```

A photon has `H = 0`. `E = -p_t` is conserved exactly by the equations, and `L_z = x p_y - y p_x` is conserved by the metric's axial symmetry.

Rays are traced backward from the camera. `TileTransport.hlsl` and `SparseTransport.hlsl` call the same `IntegrateKS`.

## Camera and observers

`Shaders/BlackHole/TetradKS.hlsl` (GPU), `Source/Physics/Tetrad.h` (CPU).

### The default observer

The default camera is the normal observer of the Kerr-Schild `t = const` slices:

```
u^mu = -g^{mu t} / sqrt(-g^{tt})  =  ( sqrt(1 + f), -f l^i / sqrt(1 + f) )
```

The code calls it `ZamoFromK` and the CPU header calls it `ZamoObserver`, but it is the slice-normal observer of the Kerr-Schild chart. It falls inward (toward the hole) and exists everywhere, including inside the horizon.

A pixel direction `d` (a unit vector of the flat scene) is mapped into this observer's rest space by the rotation-free isometry `h^(-1/2) = I + (1/sqrt(1 + f) - 1) l l^T`, where `h = I + f l l^T` is the observer's spatial metric. This keeps the angles on screen equal to the angles the observer measures. The camera momentum is then the past-directed, unit-local-energy sightline

```
q^mu = -u^mu + n^mu,     p_mu = g_{mu nu} q^nu
```

so `p.u_cam = +1` for every ray. This `p` is the traced, past-directed momentum; the physical photon momentum is `-p`, whose energy measured by the camera is `-(-p).u_cam = 1`.

`BuildTetradKS` also builds a full orthonormal tetrad by Gram-Schmidt against the metric. It is used by the tests; ray generation uses the direct construction above.

### Hovering observer (`cameraHover`)

`ObserverKS` blends from the slice-normal observer toward the hovering observer, the Boyer-Lindquist zero-angular-momentum observer, with `u_mu` proportional to `-grad t_BL`. In ingoing Kerr-Schild coordinates `t_BL = t_KS - F(r)` with `dF/dr = 2 M r / Delta`, `Delta = r^2 - 2 M r + a^2`. It keeps `r` and `theta` fixed and co-rotates with frame dragging. It exists only outside the horizon (`Delta > 0`). Inside, or where the construction fails, the code falls back to the slice-normal observer.

- `cameraHover` (0..1, `BlackHoleParams`, uploaded as `diskLook3.y`) is the blend weight. The blend is renormalised with the metric (future cones are convex, so it stays timelike).
- Near `r_+` the two observers diverge like `1/sqrt(Delta)`: a hovering camera there sees the outside sky blueshifted and squeezed into a small window.

### Moving camera (`cameraVelocityBlend`)

`CameraObserverKS` can further blend toward a supplied 4-velocity `camVel` (contravariant Kerr-Schild, hole-relative). The app supplies it from flight mode (the ship's own 4-velocity) or from timeline telemetry. `cameraVelocityBlend` (0..1) is the weight; with no valid velocity it is uploaded as 0. The pixel direction is carried from the slice-normal frame to the chosen observer by the rotation-free Lorentz boost

```
n' = n + g(n, u) / (1 + gamma) * (u + u_N),     gamma = -g(u, u_N)
```

so aberration is exact. `AnalyticShadow.hlsl` and the weak-field shortcut use the same observer as the tracer.

## Integrator

### GPU: RK4 with heuristic step caps

`IntegrateKS` (GeodesicKS.hlsl) takes classical RK4 steps. The first stage is reused between the step-size rule and the step. The affine step `h` is the minimum of:

| Cap | Expression |
|---|---|
| Initial / near field | `stepSize` (default 0.5 M, `BlackHoleParams::stepSize`); for `r > 10 M` replaced by `min(0.1 r, travelCap)` |
| Momentum change | `0.04 |P| / |dP/dlambda|` |
| Spatial travel | `travelCap / |dx/dlambda|`, with `travelCap = max(3 M, 0.1 (r - rFar - 3 M))` |
| Horizon approach | `0.15 (r - r_+) / |dr/dlambda|` |
| Thin disk | `0.15 M / speed` while `|z| < M` (thin sheet only) |
| Gas | `VolumeStepCap` (DiskVolume.hlsl): at most `H/2` of climb and `2.5 H` of travel inside the slab; never steps past the slab surface |
| Floor | `1e-8 M` |

`rFar` is the radius that holds everything a ray can hit: `max(12 M, disk outer radius, star distance + radius, object distance + 4 half-sizes)`. Inside it a step travels at most 3 M. Outside it the cap grows with distance, so a camera thousands of M away does not run out of steps on the way in.

Every step is checked against the Hamiltonian drift: the step is accepted when `|H(after) - H(before)| <= KS_H_TOL * max(|P|^2, 1)` (`|P|^2` is the plain component sum). Otherwise `h` is halved, up to 9 times. If no attempt is accepted, the ray ends as unresolved (`KS_MAXED`). `KS_H_TOL` is `1e-8` in fp64 and `3e-5` in fp32. Single precision cannot resolve `1e-8`.

Step budgets: the full render uses `maxSteps` (default 1024). The desktop preview uses a separate budget (default 384, clamped 16..4096; the shader's own default without an override is `min(maxSteps, 192)`). VR defaults to 192.

### CPU: adaptive Dormand-Prince reference

`Source/Physics/Geodesic.cpp` holds an fp64 Dormand-Prince 5(4) integrator with FSAL and a PI step controller (Hairer `dopri5` constants: `beta = 0.04`, safety 0.9, factor range 0.2..10). It has an independent null-constraint guard `|H| / p_t^2 < 1e-8` (reject and halve) and a step ceiling `h <= 0.1 (r - r_+)`. Defaults: `relTol 1e-9`, `absTol 1e-12`, capture at `r <= r_+ (1 + 1e-3)`, escape at `rho >= 1000`. It is host-only and is not used by any render path. It serves as a reference.

`Geodesic.h` also has a templated fixed-step `RK4Step` and an `AdaptiveStepSize` heuristic (momentum change, 3 M spatial leap, `0.15 (r - r_+)`, clamped to 0.02..3 M). These are used by massive particles (`Source/Physics/Particle.h`, ParticleLab) and the flight-mode ship, not by photons.

## When a ray stops

`IntegrateKS` checks, every step:

1. **Horizon.** `r <= 1.001 r_+`: absorbed (black).
2. **Guaranteed capture** (`Shaders/BlackHole/CaptureKS.hlsl`). Once a ray is inside `3 M`, and also inside the disk's inner edge or with the disk off, the code computes its conserved `(lambda, eta)` and checks the radial potential `R(r)` from the current radius down to the horizon. An inbound ray with `R > 0` all the way down has no turning point and must fall in. When nothing else (disk, star, object) can still be hit, the ray stops as absorbed above the horizon. The test is conservative: it may say "not certain" for a captured ray, but it never says "captured" for one that escapes. The `GpuShaders.CaptureShortcut*` tests check this.
3. **Escape.** `rho > rEscape` with

   ```
   rEscape = max(influence radius, 1.25 * camera distance + 4 M,
                 disk outer radius * (1 + 4 H/r) + 4 M,
                 object distance + 2 half-sizes + 4 M, star distance + star radius + 4 M)
   ```

   (`EscapeRadiusKS` in TransportCommon.hlsl). The influence radius is `influenceMul * M`, default 50 M. The escape sphere always lies beyond the camera, so the camera never starts on the boundary.
   The exit direction is the contravariant spatial velocity `dx^i/dlambda`, interpolated to where the step crossed the sphere (not where the step landed). A first-order Schwarzschild tail correction then accounts for the bending still to come between `R` and infinity:

   ```
   delta = (M / R) * (2 tan(psi/2) - sin(psi) cos(psi))
   ```

   Here `psi` is the angle between the outward radius and the ray. Without it the sky direction was off by up to `2M/R` and depended on the camera distance. The spin's contribution to this tail is not included yet.
4. **Bodies and disk.** See below. The star and the scene object are tested against the straight chord of each step. The thin disk is tested at each equatorial-plane crossing.
5. **Step budget exhausted** (`KS_MAXED`). The radiance is unknown. Both the full render and the preview draw these pixels black, never as fabricated sky. The hit mask marks them (`HIT_MAXED`, plus a flag when any sub-sample maxed) so the "hit mask" debug view shows them.

### Weak-field shortcut (far rays)

`Shaders/BlackHole/WeakField.hlsl`. A ray whose straight-line closest approach `b` stays outside everything it could hit skips the integrator and gets a closed-form deflection:

```
u = M / b,   cosT = cos(angle between ray and the direction to the hole)
alpha = 2 u (1 + cosT) + gauge + 1/2 (1 + cosT) (15 pi/4 u^2 + 128/3 u^3)      (hole ahead)
alpha = 2 M sinT / (r0 (1 - cosT)) + gauge                                    (hole behind)
gauge = (M / r0) sinT cosT
```

This is the post-Newtonian series for a source at infinity, weighted by the share of the path a finite-distance observer still covers. The `gauge` term matches the tail the integrator adds at its escape sphere. The ray direction used is the photon's own coordinate velocity, so the moving observer's aberration is included.

The threshold `b` is chosen so the series error stays under a tolerance (`WeakFieldAutoB`); `GpuShaders(F32).WeakFieldShortcutMatchesIntegrator` checks the bound against the integrator (D = 300 to 20000 M, b = 30 to 1500 M, a = 0 and 0.9, in-plane and tilted, and rays pointing away). It covers the omitted frame-dragging term (`~4 |a| u^2`) and the omitted 4th-order term (`~170 u^4`), each with 1.5x headroom. The threshold is never inside the disk, star or object reach plus 4 M (`WeakFieldReach`).

- Full render (`TileTransport.hlsl`): automatic threshold, tolerance 0.1 pixel.
- Desktop preview (`GenerateSamples.hlsl`): automatic threshold, tolerance a quarter pixel. These rays are shaded in the sample-generation pass and never enter the trace list.
- VR: a fixed impact parameter, default 12 M (`BHR_VR_WEAKFIELD`, or the "Analytic far field" slider).

### Distance tiers

`Source/App/FarTier.h` decides when the hole no longer needs tracing at all. It uses `p` (radians per pixel), `d` (camera distance), `N` (tolerance in pixels, default 1), `theta_E = sqrt(4 M / d)`, and the radius `S` of everything resolved: the larger of `M (680 / p)^(1/4)` and the reach of the disk, star and object.

```
tier 0 (traced)    d <  2 S / (N p)
tier 1 (sky only)  d >= 2 S / (N p)
tier 2 (unloaded)  d >  16 M / (N p)^2, or the hole is out of view by more than S/d + 8 M / (d N p)
```

Boundaries have 5 % hysteresis. In tier 1 the app replaces the tracer with the flat sky pass (`Shaders/FlatSpace/SkyTrace.hlsl`), which still applies the point-lens deflection (same series, black inside `b < sqrt(27) M`). It also adds the unresolved disk, star and object as one point of light. The flux of that point comes from a 32x32 traced probe image of the hole region and falls off as `1/d^2` between probes. In tier 2 the preview tracer's per-pixel targets are freed. The tiers apply only to the interactive preview: not to render jobs, VR, render mode, or the physical starfield sky.

### Analytic shadow mode

`Shaders/BlackHole/AnalyticShadow.hlsl` is an optional replacement for the full-render transport (the "Analytic shadow (closed-form Kerr)" checkbox). It has the same bindings and does not integrate. For each pixel it extracts `lambda = L_z / E` and the Carter-type constant `eta`, scans the radial potential inward from the camera for a turning point, and classifies the ray:

```
R(r) = r^4 + (a^2 - lambda^2 - eta) r^2 + 2 M ((lambda - a)^2 + eta) r - a^2 eta
```

`eta` is taken from a central-difference estimate of `d mu / d lambda`, with `mu = z / r`. A ray with no turning point that moves inward is the shadow (black). A ray that scatters is shaded by its periapsis with a warm ramp. Any other ray gets the unlensed sky at half brightness. It draws no disk and no lensed sky.

## Precision

- **Full render** (`TileTransport.hlsl`): fp64 for all strong-field math.
- **Progressive preview** (desktop) and **VR**: `SparseTransportF32.hlsl`, the same source compiled with `double` redefined to `float` and `KS_FP32` set. This changes `SqrtKS`, the divide guards (`KS_TINY 1e-30` vs `1e-300`) and the drift tolerance. `BHR_PREVIEW_FP64=1` and `BHR_VR_FP64=1` switch these back to fp64 (`SparseTransport.hlsl`).
- The fp32 path gives up accuracy for rays that orbit near the photon ring or graze the horizon. The `GpuShadersF32` tests check it against fp64 (see [Testing](Testing.md)).
- Colour, sky sampling and post-processing are float.

## The accretion disk

Parameters live in `BlackHoleParams` (`Source/BlackHole/BlackHoleParams.h`) and reach the shaders through `GpuBlackHole` (`diskParams`, `diskLook`, `diskLook2`, `diskLook3`). Defaults: inner radius 4 M, outer radius 20 M, peak temperature 4700 K, thickness `H/r = 0.05` (volumetric).

### Inner edge and ISCO

`IscoRadius()` is the prograde Bardeen-Press-Teukolsky ISCO:

```
Z1 = 1 + (1 - a*^2)^(1/3) ((1 + a*)^(1/3) + (1 - a*)^(1/3))
Z2 = sqrt(3 a*^2 + Z1^2)
r_isco = M (3 + Z2 - sqrt((3 - Z1)(3 + Z1 + 2 Z2))),      a* = a / M
```

The UI, the timeline evaluation and `BHR_DISKIN` keep the inner edge at or outside the ISCO. The default inner edge (4 M) is not tied to the ISCO (2.32 M at the default `a = 0.9`).

### Gas motion and the redshift factor

The gas moves on prograde circular equatorial orbits:

```
Omega(r) = sqrt(M) / (r^{3/2} + a sqrt(M))                    (KeplerOmegaKS, Disk.hlsl)
```

The frequency ratio between the camera and the emitter is `g = nu_obs / nu_emit = (p.u_cam) / (p.u_emit)`. The camera ray has unit local energy: the traced momentum has `p.u_cam = +1`, the arriving photon (`-p`) has energy 1 in the camera frame.

- **Thin sheet** (`DiskRedshift`): with the arriving photon's conserved energy `E` (minus the time component of its covariant momentum; the traced camera momentum is its negative, so in code `E = +P_t` and `L_z = -(x P_y - y P_x)` of the traced momentum, and the volume uses `|P.u|`) and `lambda = L_z / E`,

  ```
  g = 1 / ( u^t * E * (1 - Omega lambda) ),
  u^t = 1 / sqrt( -(g_tt + 2 Omega g_tphi + Omega^2 g_phiphi) )   (equatorial Kerr metric at r)
  ```

  `u^t` holds the gravitational redshift and transverse Doppler shift, `(1 - Omega lambda)` the line-of-sight Doppler shift (the left/right asymmetry), and `1/E` the camera's own blueshift deep in the potential well.
- **Volume** (`VolumeRedshift`, DiskVolume.hlsl): point-wise from the traced momentum, `g = 1 / |P . u_gas|` with `u_gas` proportional to `(1, -Omega y, Omega x, 0)` in Kerr-Schild and normalised by the metric. In the plane it equals the sheet formula. The `GpuShaders.DiskRedshiftMatchesCircularOrbitClosedForm` test checks both against the Bardeen closed form.

No separate Doppler or gravitational factor is applied: `g` contains both.

### Temperature profile and colour

`DiskTempShape` (Disk.hlsl) is the zero-torque thin-disk shape

```
T(r) / T_peak = (r_in / r)^{3/4} (1 - sqrt(r_in / r))^{1/4} / 0.488
```

It is zero at the inner edge and peaks at `r = (49/36) r_in`. This is the Newtonian (Shakura-Sunyaev) radial law with a zero-torque inner boundary. The temperature law is Newtonian; the gas orbits and the photon paths are relativistic. The Novikov-Thorne / Page-Thorne correction factors are not applied.

Shading (`ShadeDiskGX`):

```
T_local = T_peak * shape
T_obs   = g * T_local
emitted = BlackbodyRGB(max(T_obs, 800 K)) * emission * g^4 * shape^3 * gas(density)
```

- The hue is the blackbody colour at the observed temperature (`BlackbodyRGB`, the Tanner Helland fit, mirrored by `Utils/Math.h BlackbodyToRGB` on the CPU).
- The brightness is bolometric, **`g^4`**. The radial factor is `shape^3`, deliberately a little flatter than `T^4` so the cool outer disk stays visible. This is an artistic choice, not a calibrated spectral model.
- `gas(density) = 0.22 + 1.55 density^{3/2}` brightens the dense streaks over an inter-streak glow.
- With a sun enabled, the gas also scatters sunlight: albedo 0.35, Lambert, both faces lit, times `g^4` for the outgoing leg. The sunlight itself is not lensed or shadowed.
- Debug views (`diskDebug`, `BHR_DISKVIEW`): 1 = false-colour map of `g` (blue blueshift, red redshift), 2 = relativistic shading off (`g = 1`, lensing kept).

### Disk structure (`DiskPattern.hlsl`)

The density field is procedural: a placeholder until a particle simulation supplies real fields. It consists of fractal streaks and ridged filaments sampled in a Keplerian-sheared azimuth `u = phi + winding * (r/r_in)^{-3/2} + 2.2 ln(r/r_in)`, an `m = 2` spiral-arm modulation, and radial ring gaps (`diskGapDepth`). The edge thins into wisps over the outer third. `diskContrast` blends toward uniform gas.

### Thin sheet

When `diskThickness = 0`, the disk is an opaque-or-not sheet at `z = 0`. At each sign change of `z` the crossing is located by bisection on the cubic Hermite curve of the step (not its chord). If the crossing radius is within `[r_in, r_out]`, the ray stops there with probability equal to the local opacity `saturate(2.6 * density * opacityScale)`. The draw uses a position hash, so sub-pixel samples resolve the transparency. Otherwise the ray flies on and may hit the far side, the lensed underside, or the sky.

### Volumetric disk (`DiskVolume.hlsl`)

With `diskThickness = H/r > 0` (the default 0.05), the gas has a Gaussian vertical profile of scale height `H = (H/r) * r`. It is integrated front to back along each step:

```
col += T * S * (1 - exp(-dtau)),     T *= exp(-dtau)
dtau = sigma * dlambda / g           (gas-frame path length, so alpha_nu dl is invariant)
sigma = 4 * opacity * density * exp(-z^2 / 2H^2) / (sqrt(2 pi) H)
```

The column optical depth is defined per column, so changing the thickness does not change how transparent the disk is face-on. `S` is the same source function as the sheet. Positions inside a step follow the Hermite curve and the momentum is interpolated linearly. The full render takes 4 jittered samples per step inside the gas and the fp32 tracer takes 2, with fewer noise octaves. Vertical billow noise displaces the streak lookup so the gas does not read as stacked sheets. The march stops once the transmittance falls below `1e-3`. Whatever the ray ends on (sky, body, horizon) is composited behind the gas: `volColor + volT * background`.

**Plasma scattering** (`diskScattering`, 0..1, `diskLook3.x`): the extinction is split into absorption and grey electron scattering, with the absorption fraction `eps = x / (1 + x)`, `x = 10^(2 - 4.5 s) * density * (T / T_peak)^-3.5`. The Eddington solution for a scattering plus absorbing slab dilutes the source function near the surface:

```
S / B = 1 - (1 - eps) exp(-sqrt(3 eps) tau) / (1 + sqrt(eps))
```

The hue uses the colour-corrected temperature `f T` with `f = (S/B)^(-1/4)` (capped at 1.8), while the radiance keeps `D f^4` (at most 1). Hot scattering gas turns bluer at the same flux; cool outer gas stays an absorbing blackbody.

### Photon-ring gain

`IntegrateKS` accumulates `sweep`, the total angle a ray turns around the hole. A direct image sweeps less than about `pi`, the `n = 1` ring about `2 pi`, and higher orders more. `PhotonRingGain` multiplies disk colour by

```
lerp(1, photonRingGain, smoothstep(2 pi, 3 pi, sweep))
```

`photonRingGain` defaults to 1 (physical). It is an optional artistic exposure of long-path disk images (`BHR_RINGGAIN`, 1..12). It never adds light to the sky, captured rays, the star or the object, and it is off in the disk debug views.

The full render also uses `sweep` for anti-aliasing: any pilot sample with `sweep > 3 pi` escalates the pixel to the full sample count. Without this, the thin higher-order rings fall between the 4 baseline samples.

## Companion star

A sphere at a real position near the hole (`starPosRadius`). Its physical size comes from the hole's mass in solar masses (`bhLog10SolarMass`, default 6.6, roughly Sgr A*):

- radius in M: `R_star = 6.957e8 m * R/R_sun / (1476.6 m * 10^log10M)`;
- tidal radius `r_t = R_star (M_bh / M_star)^{1/3}`, with `M_star ~ R^{1.25}` from the main-sequence relation. The star is kept outside `max(r_t, r_isco + R_star) * 1.02`.

Each integrator step tests the star against the straight chord of the step. A star smaller than about a pixel is tested with an inflated radius (about 0.75 px at its distance) and dimmed by the area ratio, so it neither flickers nor gains light. Shading (`ShadeStar`, Disk.hlsl): blackbody hue normalised to unit luminance, linear limb darkening `1 - 0.6 (1 - mu)`, and the static-emitter shift with brightness `g^4` (`StaticEmitterRedshiftKS`, KerrSchildKS.hlsl): `g = sqrt(-g_tt) / E = sqrt(1 - f) / E` with the Kerr-Schild `f = 2 M r^3 / (r^4 + a^2 z^2) = 2 M r / Sigma`. Inside the ergosphere (`f >= 1`) no static emitter exists; `1 - f` is floored at `1e-4` there, so such a surface renders near black. `GpuShaders.StaticEmitterRedshiftMatchesKerrGtt` checks it against the Boyer-Lindquist form.

The "nearby sun" is a different thing: a direction-only disc in the sky (`SkySun` in `Shaders/FlatSpace/SkyModel.hlsli`) that also lights the disk and the scene object.

## Scene object and mesh

`Shaders/BlackHole/SceneObject.hlsl`: one solid prop described by a signed distance function (sphere, box, torus, capsule) with spin and tilt. It is sphere-traced along each step's straight chord. Hits are ordered against the star and the disk crossing along the chord. An imported triangle mesh (`.obj`, `.gltf`, `.glb`, loaded by `Source/Assets/MeshBvh.cpp`) replaces the SDF with a segment-versus-BVH test (`SceneMesh.hlsl`). The mesh is bound only in the full render; the preview shows its bounding sphere.

Shading (`ShadeObject`): ambient, Lambert sunlight with a shadow ray, and a warm term for light from the inner disk with its own shadow test. The whole result is multiplied by `g^4` for a static emitter, the same `StaticEmitterRedshiftKS` as the star, evaluated at the hit point (off the equator and at high spin this differs strongly from the Schwarzschild `sqrt(1 - 2M/r)`). The object's centre is kept at least `1.5 r_+ + 1.8` half-sizes from the hole.

## Sky

A ray that escapes looks up the sky along its lensed exit direction (`SampleSkyKS`, TransportCommon.hlsl). There are three sources:

- **Procedural** (default): `SkyColorFull` in `Shaders/FlatSpace/SkyModel.hlsli`, evaluated per ray. It has a galaxy glow, dust, nebulae and other galaxies. The same source is compiled by the host C++ (`Source/Sky/SkyModel.h`). A star catalog (`Source/Sky/SkyGenCore`) is baked into a cubemap for the paths that read a texture.
- **Cubemap**: a loaded equirectangular or cube-face image, sampled at a mip level.
- **Physical starfield** (opt-in, `Shaders/FlatSpace/Starfield.hlsli`): seeded stars at positions in space with a luminosity function and 3D dust. Distances in parsecs follow from the hole's mass.

Sky anti-aliasing is by prefiltering. The full render measures each pixel's footprint on the sky from its sub-samples' exit directions (the local lensing magnification). It then samples the cubemap at the matching mip, or gives the procedural sky that footprint as an angular radius. A magnified region gets a smaller prefilter footprint, so its stars stay sharp. Physically, lensing keeps point sources points and scales their flux by the magnification `|mu|`.

`skyExposureEV` (default -22 EV, `kRealisticSkyEV`) scales the night sky relative to the disk and the sun. At that value the stars are about as faint, next to a properly exposed disk, as they would really be. 0 EV is the sky as designed.

## Notes: where the code differs from what you might expect

- The GPU uses RK4 with the caps above and an escape radius that follows the camera, with an analytic tail correction. Adaptive Dormand-Prince exists only in the CPU reference. Crossings (disk plane, surfaces) are refined on the Hermite dense output of each step.
- The names `ZamoFromK` / `ZamoObserver` refer to the Kerr-Schild slice-normal observer. The hovering observer is the actual Boyer-Lindquist ZAMO.
