# Physics

This page describes the physics the renderer implements: the spacetime, how camera rays are built and traced, when a ray stops, and how the disk, the companion star, the scene object and the sky are shaded. It is written for someone who wants to change any of it, so every section names the file that holds the code. File names are relative to the repository root; shader files without a folder are in `Shaders/BlackHole/`.

Where the code makes a deliberate approximation, it is listed under [Approximations and limits](#approximations-and-limits) at the end.

For how these pieces fit into a frame, see [Architecture](Architecture.md). For the HLSL rules (fp32 builds, pitfalls), see [Shader conventions](Shader-Conventions.md). For how the physics is checked, see [Testing](Testing.md).

## Conventions

- Geometric units, `G = c = 1`. Signature `(-,+,+,+)`, `eta = diag(-1, 1, 1, 1)`, index order `(t, x, y, z)`. 4-vectors are stored with component 0 = `t`.
- Lengths are in world units. The hole's mass is `M = mass` (`BlackHoleParams::mass`, default 1), so with the default a world unit is one `M`. The shaders take `M` and `a` as arguments and never assume `M = 1`. Star and object distances and sizes are entered in `M` and multiplied by `mass` on upload (`ToGpu`); disk radii and the integrator step size are used as given, in world units.
- Spin `a` is dimensional and signed, `|a| <= M`; the spin axis is `+z` and the equatorial plane is `z = 0`. The UI and the timeline clamp `|a|` to `0.998 M` (the Thorne limit).
- Coordinates are Cartesian Kerr-Schild everywhere. There is no Boyer-Lindquist chart, no Carter-constant integrator and no polar-axis seam. Boyer-Lindquist quantities appear only in closed-form formulas evaluated at a point (the hovering observer, the disk redshift, the capture test and the analytic shadow).
- Rays are traced backward, from the camera into the scene.

## Spacetime: ingoing Cartesian Kerr-Schild

Implemented twice from one derivation: `Source/Physics/KerrSchild.h` (CPU, templated on `float` / `double`) and `KerrSchildKS.hlsl` (GPU).

The time coordinate `t` is ingoing Kerr-Schild time. It differs from Boyer-Lindquist time by a function of `r` alone (`t_BL = t_KS - F(r)`, `dF/dr = 2 M r / Delta`), so the conserved `p_t` (the photon energy at infinity) is the same in both charts, and so are `r`, `theta` and the angular velocity of a circular orbit.

The Kerr radius `r` is the larger positive root of

```
r^4 - (rho^2 - a^2) r^2 - a^2 z^2 = 0,        rho^2 = x^2 + y^2 + z^2
r^2 = 1/2 [ (rho^2 - a^2) + sqrt((rho^2 - a^2)^2 + 4 a^2 z^2) ]
```

Inside the ring radius (`rho^2 < a^2`) the code uses the conjugate form `r^2 = 2 a^2 z^2 / (S - A)`, `A = rho^2 - a^2`, `S = sqrt(A^2 + 4 a^2 z^2)`, to avoid cancellation.

With

```
f     = 2 M r^3 / (r^4 + a^2 z^2)                 (= 2 M r / Sigma, Sigma = r^2 + a^2 cos^2 theta)
l_mu  = ( 1, (r x + a y)/(r^2 + a^2), (r y - a x)/(r^2 + a^2), z/r )
l^mu  = (-1, same spatial components )
```

the metric and its inverse are closed form (never inverted numerically):

```
g_{mu nu} = eta_{mu nu} + f l_mu l_nu
g^{mu nu} = eta^{mu nu} - f l^mu l^nu
```

In particular `g_tt = -(1 - f)` and `g^tt = -(1 + f)`. The spatial part of `l` is a unit vector.

Outer horizon: `r_+ = M + sqrt(M^2 - a^2)` (`BlackHoleParams::OuterHorizon`, uploaded in the UBO).

The spatial derivatives `d f / d x^i` and `d l^mu / d x^i` are analytic, by the chain rule through `r(x, y, z)`:

```
dr/dx = x r / D,   dr/dy = y r / D,   dr/dz = z (r^2 + a^2) / (r D),
D = 2 r^2 - (rho^2 - a^2) = sqrt((rho^2 - a^2)^2 + 4 a^2 z^2)
```

(`EvalKSDeriv` in `KerrSchildKS.hlsl`, `InverseMetricDerivs` in `KerrSchild.h`; the CPU header also has a finite-difference version, `InverseMetricDerivsFD`, used as a test oracle).

## Geodesics: covariant-momentum Hamiltonian

`GeodesicKS.hlsl` (GPU) and `Source/Physics/Geodesic.h` (CPU) integrate null geodesics as a first-order Hamiltonian system in the covariant momentum `p_mu`:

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

A photon has `H = 0`. `p_t` is conserved exactly by the equations, and `L_z = x p_y - y p_x` by the axial symmetry. The same equations with `H = -1/2` describe massive particles (`Source/Physics/Particle.h`).

Rays are traced backward with a past-directed momentum `p` (below). The physical photon has momentum `-p`, so its energy at infinity is `E = -(-p)_t = +p_t` and its axial angular momentum is `L_z = -(x p_y - y p_x)` of the traced momentum. The shading code uses these signs.

## Camera and observers

`TetradKS.hlsl` (GPU). The CPU header `Source/Physics/Tetrad.h` has the slice-normal and static observers and a Gram-Schmidt tetrad; the CPU hovering observer used by the flight-mode ship is `ShipHoverObserver` in `Source/Physics/Ship.h`.

### The default observer

The default camera is the normal observer of the Kerr-Schild `t = const` slices:

```
u^mu = -g^{mu t} / sqrt(-g^{tt})  =  ( sqrt(1 + f), -f l^i / sqrt(1 + f) )
```

The code calls it `ZamoFromK` (GPU) and `ZamoObserver` (CPU), but it is the slice-normal observer of the Kerr-Schild chart, not the Boyer-Lindquist ZAMO. It falls inward and exists everywhere, including inside the horizon.

A pixel direction `d` (a unit vector of the flat scene, from `ReconstructWorldRayF` in `Shaders/Common/Camera.hlsl`) is mapped into this observer's rest space by the rotation-free isometry `h^(-1/2) = I + (1/sqrt(1 + f) - 1) l l^T`, where `h = I + f l l^T` is the observer's spatial metric (`CameraDirNormalKS`). Because it is an isometry of the whole direction sphere, the angles on screen equal the angles the observer measures. The camera momentum is then the past-directed, unit-local-energy sightline

```
q^mu = -u^mu + n^mu,     p_mu = g_{mu nu} q^nu
```

so `-p.u_cam = 1` for the physical photon `-p`: every ray has unit frequency in the camera frame. All redshift factors below are relative to that.

`BuildTetradKS` also builds a full orthonormal tetrad by Gram-Schmidt against the metric. It is used by the tests; ray generation uses the direct construction above.

### Hovering observer (`cameraHover`)

`ObserverKS` blends from the slice-normal observer toward the hovering observer, the Boyer-Lindquist zero-angular-momentum observer, with `u_mu` proportional to `-grad t_BL = -(dt - (2 M r / Delta) dr)`, `Delta = r^2 - 2 M r + a^2`. It keeps `r` and `theta` fixed and co-rotates with frame dragging. It exists only outside the horizon (`Delta > 0`). Inside, or where the construction fails, the code falls back to the slice-normal observer.

- `cameraHover` (0..1, uploaded as `diskLook3.y`) is the blend weight. The blend is renormalised with the metric (future cones are convex, so it stays timelike).
- Near `r_+` the two observers diverge like `1/sqrt(Delta)`: a hovering camera there sees the outside sky blueshifted and squeezed into a small window.

### Moving camera (`cameraVelocityBlend`)

`CameraObserverKS` can further blend toward a supplied 4-velocity `camVel` (contravariant Kerr-Schild, hole-relative). The app supplies it from flight mode (the ship's own 4-velocity) or from timeline telemetry. `cameraVelocityBlend` (0..1, `diskLook3.z`) is the weight; with no valid velocity it is uploaded as 0. `CameraVelocityKS` takes only the spatial part of `camVel` and solves `g(u, u) = -1` for `u^t`, because normalising all four float components loses the result to cancellation at large Lorentz factors.

The pixel direction is carried from the slice-normal frame to the chosen observer `u = gamma (u_N + beta e)` by the rotation-free Lorentz boost (`GenerateCameraRayObsKS`):

```
q = -gamma (1 - beta c) u_N + gamma (c - beta) e + n_perp,     c = g(n, e),  n_perp = n - c e
```

with `1 - beta` and `1 - c` computed from exact small quantities, so nothing cancels near the speed of light. Aberration and the camera's Doppler shift are therefore exact. The weak-field shortcut, the sky Doppler shift and `AnalyticShadow.hlsl` use the same observer as the tracer.

## Integrator

### GPU: RK4 with step caps

`IntegrateKS` (`GeodesicKS.hlsl`) takes classical RK4 steps. The first stage is reused between the step-size rule and the step (`RK4StepK1KS`), and retries of a rejected step start from the same first stage.

The initial momentum is first rescaled to `|p_t| = 1` (`pScale`). A null geodesic does not depend on the scale of its momentum, but the step caps and the drift tolerance below assume `|p| ~ 1`; a camera moving near the speed of light hands over momenta far from 1. Only the gas (which reads the absolute frequency) gets the original scale back.

The affine step `h` is the minimum of:

| Cap | Expression |
|---|---|
| Initial / near field | `stepSize` (default 0.5, `BlackHoleParams::stepSize`); for `r > 10 M` replaced by `min(0.1 r, travelCap)` |
| Momentum change | `0.04 |P| / |dP/dlambda|` |
| Spatial travel | `travelCap / |dx/dlambda|`, with `travelCap = max(3 M, 0.1 (r - rFar - 3 M))` |
| Horizon approach | `0.15 (r - r_+) / |dr/dlambda|` |
| Thin disk | `0.15 M / speed` while `|z| < M` and `r <= r_out + 4 M` (thin sheet only) |
| Gas | `VolumeStepCap` (`DiskVolume.hlsl`), see [Volumetric disk](#volumetric-disk) |
| Floor | `1e-8 M` |

Norms are plain Euclidean component norms. `rFar` is the radius that holds everything a ray can hit: `max(12 M, disk outer radius, star distance + tested radius, object distance + 4 half-sizes)`. Inside it a step travels at most 3 M. Outside it the cap grows with distance, so a camera thousands of M away does not run out of steps on the way in.

Every step is checked against the Hamiltonian drift: it is accepted when `|H(after) - H(before)| <= KS_H_TOL * max(|P|^2, 1)` (`|P|^2` is the plain component sum). Otherwise `h` is halved, up to 9 times. If no attempt is accepted, the drift is round-off that a smaller step cannot cure: the smallest step (`h / 256`) is kept and the ray goes on; the gas and the thin-sheet crossing use that step. A step that makes the Hamiltonian NaN or infinite ends the ray at once as unresolved (`KS_MAXED`). The derivative of `f` is evaluated in a scaled form (`EvalKSDeriv`), so the fp32 build stays finite to at least `1e9 M`. `KS_H_TOL` is `1e-8` in fp64 and `3e-5` in fp32; single precision cannot resolve `1e-8`. The test is on the drift of one step, not on the accumulated residual.

Step budgets: the full render uses `maxSteps` (default 1024, `BHR_MAXSTEPS`). The desktop preview uses its own budget (default 384, clamped 16..4096; without an override the shader uses `min(maxSteps, 192)`). VR defaults to 192.

### CPU: adaptive Dormand-Prince reference

`Source/Physics/Geodesic.cpp` holds an fp64 Dormand-Prince 5(4) integrator with FSAL and a PI step controller (Hairer `dopri5` constants: `beta = 0.04`, safety 0.9, factor range 0.2..10). It has an independent null-constraint guard `|H| / p_t^2 < 1e-8` (reject and halve) and a step ceiling `h <= 0.1 (r - r_+)`. Defaults: `relTol 1e-9`, `absTol 1e-12`, capture at `r <= r_+ (1 + 1e-3)`, escape at `rho >= 1000`. It is host-only and no render path uses it; it is the reference the tests compare against.

`Geodesic.h` also has a templated fixed-step `RK4Step` and an `AdaptiveStepSize` heuristic (6 % momentum change, 3 M spatial leap, `0.15 (r - r_+)`, clamped to 0.02..3 M). Massive particles (`Source/Physics/Particle.h`, ParticleLab) use these, not photons. The flight-mode ship has its own integrator, below.

### The ship

With gravity on, the flight-mode ship ([Flight mode](Flight-Mode.md)) is a unit-mass timelike geodesic of the same Hamiltonian, `H = 1/2 g^{mu nu} p_mu p_nu = -1/2`, in hole-relative Kerr-Schild coordinates (`Source/Physics/Ship.h`). Thrust and the brake change its covariant momentum at one instant; between them it coasts, and a coasting orbit must keep its constants of motion: `E = -p_t`, `L_z = x p_y - y p_x`, the Carter constant `Q` and the mass shell `H`. `Source/Physics/ShipCoast.h` integrates the coast so that it does:

- **Gauss-Legendre collocation, 3 stages** (implicit Runge-Kutta, order 6). It is symplectic, so the errors of `H` and `Q` stay bounded and oscillate instead of growing, and it keeps every linear and quadratic first integral exactly: `p_t` never changes (`E` is exact) and `L_z`, bilinear in `x` and `p`, moves only by round-off. The stage equations are solved by fixed-point iteration to round-off.
- **A fixed step in a rescaled time `s`**, `dtau = G(r) ds` with `G = r^(3/2) / sqrt(M)` (a Poincare time transformation, `K = G (H + 1/2)`, which keeps the map symplectic). Every orbit gets the same number of steps per revolution, 256, at `r = 6 M` as at `r = 1e6 M`, with short steps at periapsis and long ones at apoapsis. An unbound ship (`E > 1`) uses `G = r^(3/2) / sqrt(M + (E^2 - 1) r)`, which far out is the time to cross its own radius at its proper speed; `E` is constant over a coast, so `G` is still a function of `r` alone. A fast ship gets a smaller step so one step moves it by at most 5 % of its radius.
- **Frames only choose the instant shown.** The committed state advances by whole steps on a grid fixed when the coast starts. The state at a frame's instant is one partial step from the last grid point, its length solved (Newton) to cover exactly the remaining proper time; it is shown but never integrated from. The orbit therefore does not depend on the frame rate or the time rate, and nothing is projected, renormalised or re-seeded while coasting. The ship keeps its own unrounded position; the camera's tiered position only shows it.
- **Compensated (Kahan) sums** of the increments, so the round-off of `L_z` and the position grows like `eps sqrt(steps)` instead of `eps steps`.

At most 4096 steps are taken per frame; past that the ship falls behind real time but stays on its orbit. The ship is stopped at 1.02 times the outer horizon radius, shown at that radius (the crossing is found by bisection in the last step).

Measured over 1000 orbits (60 fps at time rate 5, and 10 M per frame; inclined, eccentric orbits of a Schwarzschild and an `a = 0.9` hole): `E` unchanged, `L_z`, `Q` and `H` within `5e-14`, and the Schwarzschild periapsis advance equal to the exact value below to `1e-12` rad per orbit. The earlier per-frame RK4 with the mass shell re-solved every frame drifted by up to `3e-7` in `L_z` and `6e-7` in `Q` over the same run. Tests (`Tests/TestShip.cpp`, `TestFlightModel.cpp`, `TestShipState.cpp`) check `E` exactly, `L_z` to `4 eps sqrt(steps)`, the order 6 of `H` and `Q` and their lack of secular growth, frame-rate and time-rate independence, and the Schwarzschild periapsis advance against the exact value `4 sqrt(P / (P - 6 + 2 e)) K(4 e / (P - 6 + 2 e)) - 2 pi` per radial period (semi-latus rectum `P` in `M`, eccentricity `e`), which in the weak field is the textbook `6 pi M / (a (1 - e^2))`.

## When a ray stops

`IntegrateKS` checks, at the start of every step:

1. **Guaranteed capture** (`CaptureKS.hlsl`). The test runs at the camera. After a negative result, it runs again only when the radius has fallen by at least 5% since the last check, below `3 M` and inside the disk's inner edge (or with the disk off). The stationary-point search uses up to 40 bisections. In fp32 it stops as soon as the midpoint rounds to an endpoint. It computes the conserved `lambda = L_z / E` and Carter-type constant `eta` from the current position and momentum, then checks that the radial potential

   ```
   R(r) = r^4 + (a^2 - lambda^2 - eta) r^2 + 2 M ((lambda - a)^2 + eta) r - a^2 eta
   eta  = (R_0(r) - (Sigma dr/dlambda / E)^2) / Delta,    R_0 = R with eta = 0,  Sigma dr/dlambda from the KS velocity
   ```

   stays positive from the current radius down to `r_+`, with a margin (`R > 1e-3 (r^4 + M^4)`) at the ends and at every stationary point of `R`. An inbound ray with no turning point must fall in. The ray then stops as absorbed, above the horizon, as soon as nothing else can still be hit: the disk is off or the ray is inside its inner edge, and the star and the object lie wholly outside `sqrt(r^2 + a^2)`. The test is conservative: it may say "not certain" for a captured ray, but never "captured" for one that escapes (`GpuShaders.CaptureShortcut*` tests).
2. **Horizon.** `r <= 1.001 r_+`: absorbed (black). Ingoing Kerr-Schild coordinates are regular at the horizon, so this is a plain radius test.
3. **Escape.** `rho > rEscape` with

   ```
   rEscape = max(influence radius, 1.25 * camera distance + 4 M,
                 disk outer radius * (1 + 4 H/r) + 4 M,
                 object distance + 2 half-sizes + 4 M, star distance + tested radius + 4 M)
   ```

   (`EscapeRadiusKS` in `TransportCommon.hlsl`; the disk term only when the disk is on). The influence radius is `influenceMul * M`, default 50 M. The escape sphere always lies beyond the camera, so the camera never starts on the boundary.
   The exit direction is the contravariant spatial velocity `dx^i/dlambda`, interpolated to where the step crossed the sphere (not where the step landed). A first-order Schwarzschild tail correction then adds the bending still to come between `R` and infinity:

   ```
   delta = (M / R) * (2 tan(psi/2) - sin(psi) cos(psi))
   ```

   where `psi` is the angle between the outward radius and the ray. Without it the sky direction would be off by up to `2M/R` and would depend on the camera distance. The spin's contribution to the tail, the first-order frame dragging deflection from `R` to infinity (`WfSpinFirst` in `WeakFieldKerr.hlsli`, about `2 M a / R^2`, 5e-4 rad at `R = 60 M`, `a = 0.9`), is added in the same place, in float in both the fp64 and fp32 builds; for `a = 0` the code path is skipped. Against the double precision integrator it removes all but about 3% of the spin tail (`WeakFieldKerr.EscapeTailCarriesTheSpinTerm`: remainder 6e-6 at `R = 60 M`, 1e-6 at 120 M, 4e-7 at 240 M, the next order falling by about 8 per doubling), and `GpuShaders.EscapeTailCarriesTheSpin` checks it on the GPU: the spin part of the R = 60 to 6000 exit difference (same ray with and without spin) went from 1.2e-5 .. 1.8e-4 rad to 8e-8 .. 2.3e-5 rad.
4. **Bodies and disk.** After each accepted step. See the sections below. The star and the scene object are tested against the straight chord of the step, and the nearer of the two along the chord wins. The thin disk is tested at each equatorial-plane crossing and wins only if it lies in front of a body hit on the same step.
5. **Step budget exhausted, or a non-finite state** (`KS_MAXED`). The radiance is unknown. Both the full render and the preview draw these pixels black, never as fabricated sky. The hit mask marks them (`HIT_MAXED`, plus `HIT_FLAG_SUB_MAXED` when any sub-sample maxed, both in `Codes.hlsli`) so the "hit mask" debug view shows them.

The integrator also accumulates `sweep`, the total angle the ray turns around the hole (sum over steps of the angle between successive position vectors). A direct image sweeps less than about `pi`, the `n = 1` ring about `2 pi`, the `n = 2` ring about `4..5 pi`. It drives the [photon-ring gain](#photon-ring-gain) and the full render's anti-aliasing.

### Weak-field shortcut (far rays)

`WeakField.hlsl`, the maths in `WeakFieldKerr.hlsli` (one source for HLSL and the C++ tests). A ray whose straight-line closest approach `b` stays outside everything it could hit (and at least 8 M from the hole), and whose orbit has an impact parameter `B` of at least 8 M (see the gate below), skips the integrator and gets a closed-form direction at infinity. The ray direction used is the photon's own coordinate velocity `g^{i nu} p_nu` (`WeakFieldPhotonDirKS`), so the moving observer's aberration is included.

**Schwarzschild, exact.** The Kerr-Schild spatial coordinates share `r` and the angular rate with Schwarzschild, so a ray leaving `x0` along `d` at angle `T` from the direction to the hole has the conserved impact parameter `B = r0 sin T / sqrt(1 - 2 M sin^2 T / r0)` and obeys `(ds/dphi)^2 = P(s) = 1 - s^2 + 2 eps s^3` with `s = B / r`, `eps = M / B`. The angle swept to infinity is `Phi_full + sigma J`, where `Phi_full` is the integral of `ds / sqrt(P)` from 0 to the turning point `s_m` and `J` the same from the observer's `s0` to `s_m`; `sigma` is +1 while the ray is still heading in and -1 past the closest approach. With `P = (s_m - s) Q(s)` and `s = s_m - t^2` the square-root singularity is gone and an 8-point Gauss-Legendre rule gives both integrals to 1e-8 (`eps <= 0.125`). The deflection of `d` is

```
alpha = Phi_full + sigma J - pi + T          (an observer at infinity: 2 Phi_full - pi = 4 eps + 15 pi/4 eps^2 + 128/3 eps^3 + ...)
```

All orders in `M`, any observer distance, either side of the closest approach, no series and no `gauge` term: the tilt of the Schwarzschild track at `r0` that the integrator adds as its escape-sphere tail is inside it. Against the double precision integrator the a = 0 error is at the float floor (1e-6 rad, the rounding of the float direction) for `B >= 8 M`; the series it replaces was off by 1e-2 rad at `b = 12 M` and 2e-4 at 40 M.

**The gate** (`WeakFieldGate.hlsli`, also compiled as C++ for the tests). The straight-line closest approach says where a ray goes; only `B` says whether the closed form applies. For a ray heading in, `B >= r0 sin T = b`, so `b >= 8 M` is enough. For a ray heading away from the hole `b` is the camera distance, which says nothing about `B`: a camera looking away sends rays with any `B` from 0 up, in the cone `sin T < 8 M / r0` around the anti-hole direction. Below `sqrt(27) M` the turning point does not exist and the closed form returns garbage or NaN. So the gate tests `B >= 8 M` on both sides of the closest approach (with spin, also the `B` of the lens shifted by `4/3 s`, which the second-order term evaluates), and those rays are traced. A non-finite result is refused in `WeakFieldDeflectionCore` with a bit test, not left to a NaN comparison in the caller. Without this test, the shortcut accepted about 40 % of the cone rays on a grid of `B` from 0 to 8 M (spin 0, 0.9 and -0.998). The worst error was 1.6 rad at 12 to 30 M, 0.3 rad at 100 to 1000 M, 3.5e-3 rad at 1e4 M and 2.6e-4 rad at 1e5 M, a speckle of sky from the wrong direction behind the camera. `WeakFieldGate.*` (CPU, against the integrator, cameras from 12 M to 1e5 M, `B` from 0 to 12 M) and `GpuShaders(F32).WeakFieldGateTracesOutboundRaysInsideEightM` (the kernel against the C++ gate and the integrator) check it. The float gate knows `B` only to about `2.4e-7 r0` (a few ulps of the angle to the hole), so a ray that close to 8 M can fall on either side; the closed form is exact there.

**Kerr.**

- First order in `M`, any order in `a`: the bending of a Schwarzschild hole displaced by `s = -a z x d` in the lens plane (the linearised Kerr field; checked against the integrator to the order of the neglected `M^2` terms).
- Second order and beyond: the exact bending minus its first order, with the displacement stretched to `4/3 s`. The equatorial `M^2 a` term of Kerr is `10 pi a M^2 / b^3`, 4/3 of the 7.5 pi the plain displaced hole gives; the transverse part (spin across the orbit plane) shows the same 4/3.
- The first-order (frame-dragging) deflection at the finite camera distance and in these coordinates: the Born integral of the integrator's own force along the straight line from the camera to infinity, plus the velocity-to-momentum conversion at the camera (the textbook `4 a M / b^2` assumes the camera at infinity and is off by about `a / r0^2`). With `d` the traced direction, `c = cosT`, `xi` the part of the camera position across the ray, `Lam = z . (x0 x d)` and `Pp` projecting across the ray:

```
delta = 2 M a [ Pp(d x z) (1 / (r0^2 (1 - c)) - 1 / (2 r0^2))
                - Lam xi (2 - c) / (r0^4 (1 - c)^2)  +  (1 + c) Pp(z x x0) / r0^3 ]
```

  (`a` is signed, the spin axis is +Z; `1 - c` is computed as `sinT^2 / (1 + c)` where `c` is near 1.)
- Terms measured against the CPU reference (`Source/Physics/Geodesic.cpp`, an observer at infinity, odd in `a`), with `n` the unit vector from the ray to the hole across the ray, `h = n x d`, `z_h = z . h`, `z_b = -z . n`, `z_k = z . d`, `u = M / B`, weighted by the share of the bending still ahead of the observer: `16 a z_k u^3` along `h`; at `u^4`: `-53 a z_h` along `n`, `-25.2 a z_b` and `35 pi a z_k` along `h`. The `u^3` values are 16.00 (z_k) and the shifted-hole remainders 5 pi/2 and 5 pi/4; the `u^4` ones are fitted to about 0.5 %.
- A finite-distance cross term `a M^2 F(cos T, sin T) / (b^2 r0)` (the first-order observer tilt times the first-order spin bending): along `n` for `z_h`, along `h` for `z_b` and `z_k`, with `F` fitted by a polynomial in `cos T` and `sin T` to the reference (`F = 16, -16, 0` for an observer far in front, falling to 0 behind the closest approach; 0.4 % residual). It matters where the camera is within a few `b`.

What is left is the `u^5` order of the spin (about `1500 a u^5`), the spin squared at `u^4` (about `10 a^2 u^4`) and the error of the fits.

The model error (`WeakFieldModelError`), the envelope of what was measured against the integrator over random spin axes, both sides of the closest approach and observers from 1.05 b to 300 b, with about 1.5x headroom:

```
E(b, r0) = |a/M| (2 f u^3 + 2000 u^5),   u = M / b,   f = 1 + 2 (b / r0)^2 (at most 3)
```

The threshold `b` (`WeakFieldAutoB`) is the smallest radius at which each of the two terms stays under half the tolerance (never below the caller's floor or 8 M); for a = 0 the bending is exact and only the 8 M limit and the floor remain:

```
b >= max( (4 f |a/M| / tol)^(1/3), (4000 |a/M| / tol)^(1/5), 8 )   (in M)
```

Measured maximum error over random orientations against the double precision integrator, the new float formula against the series it replaces (spin 0.9, observer 1000 M out, radians; an observer at 100 M gives the same picture, a little worse for the new one at 27 to 56 M, 6.5e-5 and 8e-6):

| b (M) | 12 | 16 | 20 | 27 | 40 | 56 | 80 | 120 |
|---|---|---|---|---|---|---|---|---|
| old series | 3.7e-2 | 1.1e-2 | 5.7e-3 | 2.0e-3 | 5.1e-4 | 2.0e-4 | 6.3e-5 | 1.7e-5 |
| exact + spin terms | 3.6e-3 | 7.2e-4 | 2.3e-4 | 4.8e-5 | 1.1e-5 | 5.1e-6 | 2.1e-6 | 1.2e-6 |

The radius at which the bound reaches a quarter pixel, spin 0.9 (it was `(15 pi |a| / tol)^(1/3)` before): 44 M (VR at 0.01 degrees per pixel, was 99), 31 M (a 4K view at 60 degrees, was 70), 28 M (0.05 degrees per pixel, was 58); a tenth of a pixel: 59 (was 134), 42 (was 96), 35 (was 79). Measured, not bounded, the error crosses the quarter pixel at 0.01 degrees near 28 to 30 M.

The threshold is never inside the disk, star or object reach plus 4 M (`WeakFieldReach`). `WeakFieldKerr.*` (CPU, `Tests/TestWeakFieldKerr.cpp`) checks the float formula and the radius against the double precision integrator; `GpuShaders(F32).WeakFieldShortcutMatchesIntegrator` does it for the GPU build (camera distances 100 to 20000 M, b = 16 to 1500 M, a = 0, 0.9, -0.6 and -0.9, in-plane, tilted and over the pole, and rays pointing away) and `WeakFieldKernelMatchesTheCppPort` checks the kernel against the C++ port.

- Full render (`TileTransport.hlsl`): automatic threshold, tolerance 0.1 pixel.
- Desktop preview (`GenerateSamples.hlsl`): automatic threshold, tolerance a quarter pixel, floor 8 M (the limit of the exact bending). These rays are shaded in the sample-generation pass and never enter the trace list.
- VR: a fixed impact parameter, default 12 M (`BHR_VR_WEAKFIELD`, or the "Analytic far field" slider; 0 turns it off), or, opt in, automatic as the preview's (`BHR_VR_WEAKFIELD=-1`, "Automatic far-field radius"). Where the VR ray density is thinned off-centre by a factor `q`, the automatic tolerance is a quarter pixel `/ max(q, 0.25)`. See [VR](VR.md#the-far-field-radius) for what it costs.

### Redshift cull

`Source/BlackHole/RedshiftCull.h`, applied per pixel by the preview and VR before tracing. A camera ray has unit local energy and `p_t` is conserved along it, so the camera's frequency ratio is `g = 1 / p_t`: about `1 / (2 gamma)` straight behind a fast ship. A ray with `g` under a threshold is black to within `eps` whatever it hits, and is not traced:

- sky: `SkyDopplerKS` scales a channel by at most `expm1(x) / expm1(x / g^s)`, `x` the Planck exponent of the reddest channel at 40000 K and `s` the Doppler strength; the sky's radiance is taken to be under 1e12.
- disk: radiance at most `(g G)^4 L`. `L` bounds the emission law, the scattered sunlight and the ring gain. `G` is the largest `nu_infinity / nu_gas` on the disk's orbits, `-u_t + sqrt(u_t^2 + g_tt)` maximised over the emitting region (a factor 2 of headroom on top).
- With the companion star or the scene object on, sky Doppler off, a disk debug view, or gas where its orbit is not safely timelike, nothing is culled.

`eps` is 2^-25 (zero in the rgba16f target, so the picture is bit for bit the same) for the desktop preview and for VR with post FX on, and half an 8-bit sRGB step at the display exposure for VR with post FX off.

The preview and VR also widen a ray's sky footprint by `g` (`SkyFootprintKS`): stars crowded ahead of a fast camera blend into glow instead of strobing.

### Distance tiers

`Source/App/FarTier.h` decides when the hole no longer needs tracing at all. With `p` the angle of one pixel (radians), `d` the camera distance, `N` the tolerance in pixels (default 1), and `S` the radius of everything resolved, the larger of `M (680 / p)^(1/4)` (where the omitted `170 u^4` term of the old series fell under a quarter pixel; the exact bending is far better, this is kept as a conservative bound) and the reach of the disk, star and object:

```
tier 0 (traced)    d <  2 S / (N p)
tier 1 (sky only)  d >= 2 S / (N p)
tier 2 (unloaded)  d >  16 M / (N p)^2   (the Einstein radius sqrt(4 M / d) is under N/2 pixels),
                   or the hole is out of view by more than S/d + 8 M / (d N p)
```

For a fast camera the out-of-view test uses the direction the hole appears in (aberration), and widens the region by `1 / d` where `d = gamma (1 + beta cos theta) < 1` (behind).

Boundaries have 5 % hysteresis. In tier 1 the app replaces the tracer with the flat sky pass (`Shaders/FlatSpace/SkyTrace.hlsl`), which still applies the point-lens deflection (the same series, black inside `b < sqrt(27) M`). It also draws the unresolved disk, star and object as one point of light whose flux comes from a 32x32 traced probe of the hole region and falls off as `1/d^2` between probes. In tier 2 the preview tracer's per-pixel targets are freed. The tiers apply only to the interactive preview: not to render jobs, VR, render mode, or the physical starfield sky. How the app switches is on [Architecture](Architecture.md#distance-tiers).

### Analytic shadow mode

`AnalyticShadow.hlsl` is an optional replacement for the full-render transport (the "Analytic shadow (closed-form Kerr)" checkbox). It has the same bindings and does not integrate the ray to the end. For each pixel it takes `lambda = L_z / E` from the camera momentum and the Carter-type constant

```
eta = (Sigma / E)^2 (dmu/dlambda)^2 / (1 - mu^2) - mu^2 (a^2 - lambda^2 / (1 - mu^2)),   mu = z / r
```

with `dmu/dlambda` from a central difference of two tiny RK4 steps. It scans `R(r)` (above) inward from the camera for a turning point. A ray with no turning point that moves inward is the shadow (black). A ray that turns is shaded by its periapsis with a warm ramp (bright near the photon orbit). Any other ray gets the unlensed sky at half brightness. It draws no disk and no lensed sky.

## Precision

- **Full render** (`TileTransport.hlsl`): fp64 for all strong-field math.
- **Progressive preview** (desktop) and **VR**: `SparseTransportF32.hlsl`, the same source compiled with `double` redefined to `float` and `KS_FP32` set. This changes `SqrtKS`, the divide guards (`KS_TINY` `1e-30` instead of `1e-300`), the drift tolerance, and the gas sampling (fewer samples and noise octaves). `BHR_PREVIEW_FP64=1` and `BHR_VR_FP64=1` switch these back to fp64 (`SparseTransport.hlsl`).
- The fp32 path gives up accuracy for rays that orbit near the photon ring or graze the horizon. The `GpuShadersF32` tests check it against fp64 (see [Testing](Testing.md)).
- DXC lowers `sqrt(double)` through single precision, so the fp64 shaders use `SqrtKS`: it rescales the argument by an exact power of 4, takes a float seed and refines it with two Newton steps in double.
- Colour, sky sampling, the disk pattern and post-processing are float.

## The accretion disk

Parameters live in `BlackHoleParams` (`Source/BlackHole/BlackHoleParams.h`) and reach the shaders through `GpuBlackHole` (`diskParams`, `diskLook`, `diskLook2`, `diskLook3`). Defaults: inner radius 4, outer radius 20, peak temperature 4700 K, thickness `H/r = 0.05` (volumetric), prograde.

### Orbit direction and ISCO

The disk's orbit direction is its own parameter, `diskDirection = s` (`+1` counterclockwise about `+z`, `-1` clockwise), carried in the sign of the uploaded enable flag. It is not tied to the sign of the spin: `s a > 0` is a prograde disk, `s a < 0` a retrograde one, and sweeping the spin through 0 changes the disk continuously.

`IscoRadius()` is the Bardeen-Press-Teukolsky ISCO for that direction:

```
a* = s a / M
Z1 = 1 + (1 - a*^2)^(1/3) ((1 + |a*|)^(1/3) + (1 - |a*|)^(1/3))
Z2 = sqrt(3 a*^2 + Z1^2)
r_isco = M (3 + Z2 -+ sqrt((3 - Z1)(3 + Z1 + 2 Z2)))      (- prograde, a* >= 0; + retrograde)
```

The UI, the timeline evaluation and `BHR_DISKIN` keep the inner edge at or outside the ISCO. The default inner edge (4) is not tied to the ISCO (2.32 M for a prograde disk at the default `a = 0.9 M`).

### Gas motion and the redshift factor

The gas moves on circular equatorial orbits:

```
Omega(r) = s sqrt(M) / (r^{3/2} + s a sqrt(M))                  (KeplerOmegaKS, Disk.hlsl)
```

A Boyer-Lindquist circular orbit has the same `u^t` and `u^phi` in Kerr-Schild, and `d/dphi` at fixed `(r, theta)` is `(-y, x, 0)` in Kerr-Schild Cartesian, so the gas 4-velocity is `u = u^t (1, -Omega y, Omega x, 0)`.

The frequency ratio between the camera and the emitter is `g = nu_obs / nu_emit = (-k.u_cam) / (-k.u_emit)` for the physical photon `k = -p`, and `-k.u_cam = 1` by construction of the camera ray.

- **Thin sheet** (`DiskRedshift`): with the photon's conserved energy `E = +P_t` and `lambda = L_z / E` (signs as in [Geodesics](#geodesics-covariant-momentum-hamiltonian)),

  ```
  g = 1 / ( u^t * E * (1 - Omega lambda) ),
  u^t = 1 / sqrt( -(g_tt + 2 Omega g_tphi + Omega^2 g_phiphi) )
  g_tt = -(1 - 2M/r),  g_tphi = -2 M a / r,  g_phiphi = r^2 + a^2 + 2 M a^2 / r     (equatorial Boyer-Lindquist)
  ```

  `u^t` holds the gravitational redshift and transverse Doppler shift, `(1 - Omega lambda)` the line-of-sight Doppler shift (the left/right asymmetry), and `1/E` the camera's own blueshift deep in the potential well (dropping it would assume an observer at infinity: about 13 % low in `g` for a camera at 9 M). Where no circular orbit exists (`u` not timelike) `g = 0`.
- **Volume** (`VolumeRedshift`, `DiskVolume.hlsl`): point-wise from the traced momentum, `g = 1 / |P . u_gas|`, with `u_gas` normalised by the full Kerr-Schild metric at the sample point. In the plane it equals the sheet formula (`P_t + Omega P_phi = E (1 - Omega lambda)`), and off the plane it stays defined. The `GpuShaders.DiskRedshiftMatchesCircularOrbitClosedForm` test checks both against the closed form.

No separate Doppler or gravitational factor is applied: `g` contains both.

### Temperature profile and colour

`DiskTempShape` (`Disk.hlsl`) is the zero-torque thin-disk shape

```
x = r_in / r
T(r) / T_peak = x^{3/4} (1 - sqrt(x))^{1/4} / 0.488
```

It is zero at the inner edge and peaks at `r = (49/36) r_in`, where it is 1 (`0.488` is the maximum of the unnormalised shape). This is the Newtonian (Shakura-Sunyaev) radial law with a zero-torque inner boundary; the Novikov-Thorne / Page-Thorne relativistic correction factors are not applied. The gas orbits and the photon paths are fully relativistic.

Shading (`ShadeDiskGX`):

```
T_local = T_peak * shape
T_obs   = g * T_local
emitted = BlackbodyRGB(max(T_obs * f_col, 800 K)) * emission * g^4 * shape^3 * gas(density) * D
```

- The hue is the blackbody colour at the observed temperature (`BlackbodyRGB`, the Tanner Helland fit, mirrored on the CPU by `BlackbodyToRGB` in `Source/Utils/Math.h`).
- The brightness is bolometric, **`g^4`**. The radial factor is `shape^3`, deliberately a little flatter than `T^4` so the cool outer disk stays visible. `emission` (`diskEmission`, default 2.6) is an exposure, not a physical luminosity.
- `gas(density) = 0.22 + 1.55 density^{3/2}` brightens the dense streaks over an inter-streak glow.
- `f_col` and `D` are 1 except in the scattering volume (below).
- With a sun enabled, the gas also scatters sunlight: albedo 0.35, Lambert, both faces lit (`|n.l|` with `n` the disk normal), scaled by `0.25 + 0.75 density` and by `g^4` for the outgoing leg.
- Debug views (`diskDebug`, `BHR_DISKVIEW`): 1 = false-colour map of `g` (blue blueshift, red redshift, one stop of `log2 g` saturates), 2 = relativistic shading off (`g = 1` for the disk and the sky; lensing kept).

### Disk structure (`DiskPattern.hlsl`)

The density field (0..1) is procedural and static: a stand-in for a simulated gas field. It consists of fractal streaks and ridged filaments sampled in a Keplerian-sheared azimuth

```
u = phi + w (r/r_in)^{-3/2} + 2.2 sign(w) ln(r/r_in)
```

(`DiskShearAzimuth`; the winding `w` is `diskWinding`, signed with the orbit direction so the spiral always trails), an `m = 2` spiral-arm modulation, and radial ring gaps (`diskGapDepth`). The edge thins into wisps over the outer third (from `0.62 r_out`). `diskContrast` blends toward uniform gas.

### Thin sheet

When `diskThickness = 0`, the disk is an infinitely thin sheet at `z = 0`. At each sign change of `z` the crossing is located by bisection (10 halvings) on the cubic Hermite curve of the step (positions and velocities at both ends), not on its chord. If the crossing radius is within `[r_in, r_out]`, the ray stops there with probability equal to the local opacity `saturate(2.6 * density * opacityScale)`. The draw uses a hash of the crossing position, so sub-pixel samples resolve the transparency. Otherwise the ray flies on and may hit the far side, the lensed underside, or the sky.

### Volumetric disk

`DiskVolume.hlsl`. With `diskThickness = H/r > 0` (the default 0.05), the gas has a Gaussian vertical profile of scale height `H = (H/r) * r`. It is integrated front to back along each accepted step, from the step's start up to any solid body that cut the step short:

```
col += T * S * (1 - exp(-dtau)),     T *= exp(-dtau)
dtau  = sigma * dlambda / g          (gas-frame path length |P.u_gas| dlambda: alpha_nu dl is invariant)
sigma = 4 * opacity * density * exp(-z^2 / 2H^2) / (sqrt(2 pi) H)
```

- The optical depth is defined per column (`4 * opacity * density` through the whole slab face-on), so changing the thickness does not change how transparent the disk is seen face-on. `S` is the same source function as the sheet.
- Gas exists only for `r_in <= r <= r_out` and within 4 scale heights of the plane (`VOL_SLAB_SIGMAS`).
- Sample positions inside a step follow the Hermite curve; the momentum is interpolated linearly. The full render takes 4 jittered samples per step inside the gas, the fp32 tracer 2, with fewer noise octaves.
- Step cap (`VolumeStepCap`, active for `0.8 r_in < r < 1.3 r_out`): inside the slab a step may climb or drop at most `H/2` and travel at most `2.5 H`; outside it a step travels at most the distance to the slab surface (but at least `H/2`), so it cannot enter and leave the gas unseen.
- Vertical billow noise (mean 1) redistributes the density and displaces the streak lookup by up to `0.9 H`, so the gas does not read as stacked sheets. The optical depth uses the unclipped density, the emission law the clipped one.
- The march stops once the transmittance falls below `1e-3` (`KS_VOLUME`). Whatever the ray ends on (sky, body, horizon) is composited behind the gas: `volColor + volT * background`.

**Plasma scattering** (`diskScattering`, 0..1, `diskLook3.x`, volume only): the extinction is split into absorption and grey electron scattering, with the absorption fraction

```
eps = x / (1 + x),   x = 10^(2 - 4.5 s) * density * (T / T_peak)^-3.5      (Kramers-like absorption)
```

The Eddington solution for a scattering plus absorbing slab (Mihalas) gives the source function at vertical optical depth `tau` from the nearer face (`tau = 1/2 tau_col erfc(|z| / (sqrt(2) H))`):

```
D = S / B = 1 - (1 - eps) exp(-sqrt(3 eps) tau) / (1 + sqrt(eps))
```

The hue uses the colour-corrected temperature `f_col T` with `f_col = D^(-1/4)` (capped at 1.8), while the radiance is scaled by `D f_col^4` (1 below the cap). The disk temperature is an effective temperature, fixed by the dissipated flux, so the flux is unchanged: hot scattering gas turns bluer at the same flux, and cool outer gas stays an absorbing blackbody. `s = 0` skips the model (pure absorption).

### Photon-ring gain

`PhotonRingGain` multiplies the colour of a thin-sheet disk hit by

```
lerp(1, photonRingGain, smoothstep(2 pi, 3 pi, sweep))
```

`photonRingGain` defaults to 1 (physical). It is an optional artistic exposure of long-path disk images (`BHR_RINGGAIN`, 1..12). It never adds light to the sky, captured rays, the star, the object or the gas, and it is off in the disk debug views.

The full render also uses `sweep` for anti-aliasing: any pilot sample with `sweep > 3 pi` escalates the pixel to the full sample count. Each higher-order ring is about `e^-pi` (1/23) the width of the one outside it, so the thin rings otherwise fall between the 4 baseline samples.

## Companion star

A sphere at a real position near the hole (`starPosRadius`, hole-relative). Its physical size comes from the hole's mass in solar masses (`bhLog10SolarMass`, default 6.6, roughly Sgr A*):

- radius in M: `R_star = 6.957e8 m * R/R_sun / (1476.6 m * 10^log10M)` (`StarRadiusM`);
- tidal radius `r_t = R_star (M_bh / M_star)^{1/3}`, with `M_star = (R/R_sun)^{1.25}` solar masses from the main-sequence relation `R ~ M^0.8`. The star's distance is kept at or above `max(r_t, r_isco + R_star) * 1.02` (`StarMinDistanceM`).

Each step tests the star against the straight chord of the step. A star smaller than about a pixel is tested with a radius of at least 0.75 px at its distance from the camera and dimmed by the area ratio, so it neither flickers nor gains light.

Shading (`ShadeStar`, `Disk.hlsl`): the blackbody hue normalised to unit luminance (scaled by the radiance setting), linear limb darkening `1 - 0.6 (1 - mu)`, and the static-emitter shift with brightness `g^4` (`StaticEmitterRedshiftKS`, `KerrSchildKS.hlsl`):

```
g = sqrt(-g_tt) / E = sqrt(1 - f) / E,     f = 2 M r^3 / (r^4 + a^2 z^2)
```

with `E = |P_t|` of the camera ray. Inside the ergosphere (`f >= 1`) no static emitter exists; `1 - f` is floored at `1e-4` there, so such a surface renders near black. `GpuShaders.StaticEmitterRedshiftMatchesKerrGtt` checks it against the Boyer-Lindquist form. The UI side of the star is on [Sky and starfield](Sky-and-Starfield.md#companion-star).

The "nearby sun" is a different thing: a direction-only disc in the sky (`SkySun` in `Shaders/FlatSpace/SkyModel.hlsli`) that also lights the disk and the scene object.

## Scene object and mesh

`SceneObject.hlsl`: one solid prop described by a signed distance function (sphere, box, torus, capsule) with spin and tilt. Each step sphere-traces it along the step's straight chord, and the hit is ordered against the star and the disk crossing along the same chord. An imported triangle mesh (`.obj`, `.gltf`, `.glb`, normalised to half-extent 1 and loaded by `Source/Assets/MeshBvh.cpp`) replaces the SDF with a segment-versus-BVH test (`SceneMesh.hlsl`, a port of `bhr::mesh::IntersectSegment`). The mesh is bound only in the full render; the preview shows its bounding sphere.

Shading (`ShadeObject`):

- a small ambient term (`0.012 albedo`);
- Lambert sunlight in the sun's hue. The sun's visibility (`ObjLightVisibility`) is a straight shadow segment tested against the object itself, against the hole (a straight path passing within `3 sqrt(3) M` of the hole is blocked) and against the disk gas where the path crosses the plane (dimmed by the same density field);
- a warm term for light from the inner disk, treated as a point light at the hole with inverse-square falloff, with a self-shadow test toward the hole.

The whole result is multiplied by `g^4` for a static emitter at the hit point, the same `StaticEmitterRedshiftKS` as the star (off the equator and at high spin this differs strongly from the Schwarzschild `sqrt(1 - 2M/r)`). The object's centre is kept at least `1.5 r_+ + 1.8` half-sizes from the hole.

## Sky

A ray that escapes looks up the sky along its lensed exit direction (`SampleSkyKS`, `SkyLookup.hlsl`, shared by every tracer). The three sources (procedural per-ray sky, cubemap, physical starfield) are described on [Sky and starfield](Sky-and-Starfield.md).

**Anti-aliasing by prefiltering.** The full render measures each pixel's footprint on the sky from its sub-samples' exit directions: the change in exit direction divided by the change in camera-ray direction, averaged, is the local angular magnification of the lens map. It then samples the cubemap at the matching mip, or gives the procedural sky that footprint as an angular radius. A magnified region gets a smaller footprint, so its stars stay points and get brighter, which is what lensing does to point sources (flux scaled by the magnification `|mu|`). The preview and VR use the unlensed pixel footprint.

**Stars through the lens map (full render, physical starfield).** Point stars sampled once per sub-sample do not conserve flux: a star's brightness would depend on where it falls among the pixel's sub-samples, so stars strobe as the camera moves. Where all four pilot samples see the same image of the sky (all escape, by the same path, no sample near the ring, about the same swept angle), the lens map is linear over the pixel, and its Jacobian `J = d(exit direction) / d(pixel)` is fitted to the pilots by least squares (with a fifth sample when the three off-centre pilots lie nearly on one line, about 1% of pixels; the fit's residual must stay below about 1.5% of a pixel step). The starfield is then evaluated once per pixel at the centre sample's exit direction: a star at sky offset `D` lands at screen offset `uv = J^-1 D`, and the pixel gets `F W(uv) / |det J|`, where `F` is the star's flux, `1 / |det J|` the point-source magnification per pixel and `W` an isotropic screen Gaussian (sigma 0.4 px, `SF_PIXEL_SIGMA`) integrated over the pixel box (`erf`, Abramowitz and Stegun 7.1.26). The `W` of all pixels sum to 1 wherever the image falls, so the flux is the same under sub-pixel motion, and a mirror image (`det J < 0`) works unchanged. The star's angular radius `R` adds `R^2 / 4` per axis on the sky, so near a caustic (`det J -> 0`) the image spreads along the squeezed axis instead of growing without bound, and from one to two pixels across a star fades into its limb-darkened disc, which carries the same flux. Pixels on the rim, the ring or mixed outcomes keep the per-sample evaluation. Code: `TileTransport.hlsl`, `SfKernelPixel` / `SfStarWeight` / `SfAddStar` in `Starfield.hlsli`; tests `GpuShaders.StarKernelConservesFluxUnderSubPixelMotion` and `GpuShaders.StarKernelPointToDiscIsContinuous`.

**Sky Doppler shift** (`SkyDopplerKS`, `SkyDoppler.hlsli`). The sky is a static source at infinity, and the camera ray has unit local frequency, so the frequency ratio is `g = 1 / P_t` of the camera ray. It holds the camera's motion (blueshift ahead, redshift behind) and its depth in the potential well together. Since `I_nu / nu^3` is invariant, a blackbody at `T` is seen as the blackbody at `g T`. The starfield evaluates the V-band radiance and hue at the shifted temperature of
each photosphere. For unresolved glow, two quadrature points sample each band's
log luminosity distribution on the main sequence. Giants have a fixed temperature
per band, so their mean flux follows directly from the mean luminosity. The emitted
wavelength is the observed wavelength times the frequency ratio, so the approximate
inverse-wavelength dust law divides optical depth by that ratio.

For the sun and skies supplied as RGB, each colour is read as a blackbody: its colour temperature is fitted from the blue/red ratio (Planck, Newton iterations from the Wien estimate, clamped to 1000..40000 K), and each channel is scaled by the Planck ratio at its effective wavelength (0.610, 0.550, 0.465 um):

```
B_nu(g T) / B_nu(T) = (exp(x) - 1) / (exp(x / g) - 1),     x = h c / (lambda k T)
```

`skyDoppler` (0..1, default 1, `diskLook3.w`) scales `log g`; 0 shows the sky as authored. Disk debug view 2 also turns it off. `GpuShaders.SkyDopplerTurnsABlackbodyIntoTheBlackbodyAtGT` checks it.

`skyExposureEV` (default -22 EV, `kRealisticSkyEV`) scales the night sky relative to the disk and the sun. At that value a star is about as faint, next to a properly exposed disk, as it really is; 0 EV is the sky as designed.

## Approximations and limits

What the renderer deliberately does not model, in one place:

- **Disk physics.** The temperature law is the Newtonian zero-torque profile, without Novikov-Thorne factors. The brightness uses `shape^3` rather than `T^4`, and the emission scale is an exposure. The colour is the Tanner Helland blackbody fit, used as linear RGB. The density field is procedural and static (no time dependence).
- **Gas.** Emission plus absorption along the ray, with the scattering option entering only through the Eddington source function; no scattered light is transported between rays. The momentum inside a step is interpolated linearly.
- **Illumination.** Sunlight on the disk and the object, and disk light on the object, travel in straight lines: they are not lensed. Disk light on the object has no shadow from the hole or the gas. Only the outgoing leg's `g^4` is applied to scattered sunlight.
- **Bodies.** The star and the object are tested against straight chords of each step. Far from the hole, where a body can exist, a step's path is straight to well under a pixel. The star and the object are static emitters (they do not orbit).
- **Escape tail.** The Schwarzschild bending beyond the escape sphere is first order in `M/R` (the second order, about `(M/R)^2`, is left, 2e-4 rad at `R = 60 M` for a ray leaving sideways); the spin part is first order in `M a / R^2`.
- **Weak-field shortcut.** Omits the cubic spin term and the fourth-order term, within the chosen tolerance.
- **Sky Doppler.** The sun and RGB skies use fitted blackbody temperatures. Stars use their generated temperatures.
- **Integrator.** RK4 with heuristic caps and a drift test on the GPU; adaptive Dormand-Prince exists only in the CPU reference. Crossings (disk plane, gas samples) use the Hermite dense output of each step.
- **Precision.** fp32 (preview, VR) loses accuracy near the photon ring and the horizon; the full render is fp64.
- **Names.** `ZamoFromK` / `ZamoObserver` are the Kerr-Schild slice-normal observer; the hovering observer is the actual Boyer-Lindquist ZAMO.
