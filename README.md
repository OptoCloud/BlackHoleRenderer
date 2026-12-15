<div align="center">

# Black Hole Renderer

A physically based renderer for a rotating (Kerr) black hole, written in C++20 with Vulkan 1.3 compute shaders.

<img src="https://img.shields.io/badge/license-GPLv3-blue" alt="License: GPLv3">
<img src="https://img.shields.io/badge/C%2B%2B-20-blue" alt="C++20">
<img src="https://img.shields.io/badge/Vulkan-1.3-red" alt="Vulkan 1.3">
<img src="https://img.shields.io/badge/platform-Windows%20%7C%20Linux-lightgrey" alt="Platform: Windows | Linux">

</div>

<p align="center">
  <img src="docs/images/hero.jpg" alt="Kerr black hole with a volumetric gas accretion disk, its far side lensed over and under the shadow" width="100%">
</p>

Rays are traced backwards from the camera as null geodesics of the Kerr metric in ingoing Cartesian Kerr-Schild coordinates (spin along +Z), so there is no Boyer-Lindquist coordinate singularity on the spin axis. The final image is traced in double precision; an interactive single-precision preview runs while you move.

## Features

- **Geodesics**: covariant-momentum Hamiltonian in HLSL compute shaders (`Shaders/BlackHole/GeodesicKS.hlsl`), RK4 with step caps on the GPU. A CPU reference integrator (adaptive Dormand-Prince) is used by the tests.
- **Two renderers**: a tiled fp64 full render with supersampling (`Source/BlackHole/TileRenderer`) and a progressive fp32 preview (`Source/Progressive/SparseRenderer`) that also drives VR. Analytic shadow and weak-field / far-field shortcuts skip work where the full trace is not needed.
- **Accretion disk**: an infinitely thin sheet or a volumetric gas disk, with gravitational redshift, Doppler shift and relativistic beaming (g^4 bolometric), blackbody colour, optional electron scattering and a photon ring gain.
- **Scene**: a nearby sun, a companion star, a primitive or imported mesh object (.obj, .gltf or .glb, geometry only).
- **Sky**: a procedural sky (stars, galaxy glow, dust, nebulae), a loaded texture (equirectangular or cubemap faces), or the opt-in physical starfield: every point is a star at a real distance from a seeded galaxy model with 3D dust, at physical brightness. Enable it with "Physical starfield" on the Sky page of the Adjustments panel (procedural sky must be on), or with `"skyStarfield": true` in a scenario or timeline key.
- **Camera and flight**: orbit and free-fly cameras, a flight mode (thrusters, brake, stabilised RCS) where the camera is a ship with its own 4-velocity and a cockpit HUD (speed in c, acceleration and tidal acceleration in g).
- **Timeline**: keyframed camera and parameter animation saved as JSON, rendered interactively or headless as an EXR sequence.
- **VR**: SteamVR headsets through OpenVR, plus a simulated headset for development.
- **Post-processing** (CPU, shared by the app and the `PostProcessor` CLI): ACES / AgX / Reinhard tonemapping, lens-PSF bloom, diffraction spikes, lens flare and ghosts, grain, lens dirt, and simulated camera failures.
- **Output**: multi-layer EXR with the linear image plus debug channels (hit mask, step count, closest approach, SSAA sample count, escape direction).

## Gallery

Rendered headless with `--render-still` and graded with `PostProcessor`.

<table>
  <tr>
    <td width="50%" align="center">
      <a href="docs/images/thin-disk.jpg"><img src="docs/images/thin-disk.jpg" alt="Thin disk" width="100%"></a>
      <br><sub>Thin disk</sub>
    </td>
    <td width="50%" align="center">
      <a href="docs/images/edge-on.jpg"><img src="docs/images/edge-on.jpg" alt="Nearly edge-on" width="100%"></a>
      <br><sub>Nearly edge-on</sub>
    </td>
  </tr>
  <tr>
    <td width="50%" align="center">
      <a href="docs/images/high-spin.jpg"><img src="docs/images/high-spin.jpg" alt="Spin a = 0.998, disk reaching close in" width="100%"></a>
      <br><sub>Spin a = 0.998, disk reaching close in</sub>
    </td>
    <td width="50%" align="center">
      <a href="docs/images/companion-star.jpg"><img src="docs/images/companion-star.jpg" alt="Companion star and its lensed image" width="100%"></a>
      <br><sub>Companion star and its lensed image</sub>
    </td>
  </tr>
  <tr>
    <td width="50%" align="center">
      <a href="docs/images/einstein-ring.jpg"><img src="docs/images/einstein-ring.jpg" alt="Procedural sky bent into an Einstein ring" width="100%"></a>
      <br><sub>Procedural sky bent into an Einstein ring</sub>
    </td>
    <td width="50%" align="center">
      <a href="docs/images/starfield.jpg"><img src="docs/images/starfield.jpg" alt="Physical starfield with 3D dust" width="100%"></a>
      <br><sub>Physical starfield with 3D dust</sub>
    </td>
  </tr>
</table>

### Post-processing

One render, put through different cameras and recordings. The raw EXR is never modified.

<table>
  <tr>
    <td width="50%" align="center">
      <a href="docs/images/post-vhs.jpg"><img src="docs/images/post-vhs.jpg" alt="VHS tape, simulated as signals" width="100%"></a>
      <br><sub>VHS tape, simulated as signals</sub>
    </td>
    <td width="50%" align="center">
      <a href="docs/images/post-camera-failure.jpg"><img src="docs/images/post-camera-failure.jpg" alt="Camera failure: heat and radiation" width="100%"></a>
      <br><sub>Camera failure: heat and radiation</sub>
    </td>
  </tr>
  <tr>
    <td width="50%" align="center">
      <a href="docs/images/post-cracked-lens.jpg"><img src="docs/images/post-cracked-lens.jpg" alt="Cracked cover glass under tidal stress" width="100%"></a>
      <br><sub>Cracked cover glass under tidal stress</sub>
    </td>
    <td width="50%" align="center">
      <a href="docs/images/post-video-feed.jpg"><img src="docs/images/post-video-feed.jpg" alt="Transport and codec failures" width="100%"></a>
      <br><sub>Transport and codec failures</sub>
    </td>
  </tr>
</table>

## Requirements

- A GPU with Vulkan 1.3 and the `shaderFloat64` and `shaderInt64` features (the device is rejected without them).
- **Windows**: Visual Studio 2026 (generator "Visual Studio 18 2026") and the CMake bundled with it, or any CMake new enough to know that generator. Older standalone CMake fails with `could not create CMAKE_GENERATOR`.
- **Linux**: built and tested by CI on Ubuntu 24.04; the apt packages it installs are listed in `.github/workflows/build.yml`.
- CMake 3.25 or newer, the [Vulkan SDK](https://vulkan.lunarg.com/) (provides the loader and DXC, which compiles the HLSL to SPIR-V), and [vcpkg](https://vcpkg.io/) with `VCPKG_ROOT` set. Dependencies come from `vcpkg.json` in manifest mode.
- CUDA is optional and only used by ParticleLab's particle backend (it falls back to CPU threads). The renderer and post-processing do not use it.

## Build

```
cmake --preset default
cmake --build build --config Release --parallel
```

The `default` preset uses `$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake`. Without presets:
`cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake`.

Executables land in `build/bin/<Config>/` (multi-config generators, Windows) or `build/bin/` (single-config). Compiled shaders are copied next to them under `Shaders/`. There is no shader hot reload: an HLSL change needs a rebuild. See [Building](docs/Building.md) for options and pitfalls.

## Run

Run from the bin directory: shaders are loaded from `Shaders/` relative to the working directory.

```
BlackHoleRenderer                       # opens on the main menu
BlackHoleRenderer --no-startup          # skip the main menu (also BHR_NOSTARTUP=1)
BlackHoleRenderer --vr                  # SteamVR headset, falls back to the desktop if none
BlackHoleRenderer --vr-sim              # simulated headset (development only)

BlackHoleRenderer --render-still out.exr [--timeline t.json --time s] [options]
BlackHoleRenderer --render-sequence t.json --out dir [--name prefix] [options]
options: --size WxH  --duty 0.05..1  --budget ms  --draft
```

Headless jobs show only a progress window, ignore input, and exit when done (exit code 0 on success, 2 on failure). `--size` sets the offscreen render size and may exceed the monitor. Many settings can also be set with `BHR_*` environment variables, listed in [Environment Variables](docs/Environment-Variables.md).

Other tools built alongside the app: `PostProcessor` (grades an EXR, e.g. `PostProcessor in.exr out.exr --png out.png`), `FlareLab` (lens-flare tuning), `ParticleLab` (GR particle simulator) and `SkyPreview` (sky look-dev).

## Tests

One GoogleTest executable, `BlackHoleTests`, registered with CTest.

```
ctest --test-dir build -C Release --output-on-failure
BlackHoleTests --gtest_filter=-GpuShaders*     # CPU-only suites
BlackHoleTests --gtest_filter=GpuShaders*      # GPU harness: runs the shipped HLSL on Vulkan
```

The GPU suites skip themselves without an fp64-capable Vulkan device; `BHR_TEST_GPU=<name substring>` picks the device. See [Testing](docs/Testing.md).

## Repository layout

```
Source/                   C++ modules (App, BlackHole, Progressive, Renderer, Physics, Sky, VR, UI, ...)
Shaders/                  HLSL compute shaders (BlackHole, Progressive, FlatSpace, Composite, Post, Tests, ...)
Tests/                    GoogleTest suites and the GPU shader harness
Assets/                   runtime assets (menu art, scenes, configs, benchmarks, textures)
cmake/                    shader compilation
vcpkg-overlay/            local vcpkg port overrides
docs/                     user and developer documentation
```

## Documentation

- [Home](docs/Home.md)
- [Building](docs/Building.md), [Running](docs/Running.md), [Headless Rendering](docs/Headless-Rendering.md)
- [Timeline](docs/Timeline.md), [Flight Mode](docs/Flight-Mode.md), [VR](docs/VR.md)
- [Sky and Starfield](docs/Sky-and-Starfield.md), [Post-Processing](docs/Post-Processing.md)
- [Physics](docs/Physics.md), [Architecture](docs/Architecture.md), [Shader Conventions](docs/Shader-Conventions.md), [Testing](docs/Testing.md)
- [Environment Variables](docs/Environment-Variables.md), [FAQ](docs/FAQ.md)
- [Contributing](CONTRIBUTING.md)

## License

GNU General Public License v3.0. See [LICENSE](LICENSE).
