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
- **Two renderers**: a tiled fp64 full render with supersampling (`Source/Trace/TileRenderer`) and a progressive fp32 preview (`Source/Progressive/SparseRenderer`) that also drives VR. Analytic shadow and weak-field / far-field shortcuts skip work where the full trace is not needed.
- **Accretion disk**: an infinitely thin sheet or a volumetric gas disk, with gravitational redshift, Doppler shift and relativistic beaming (g^4 bolometric), blackbody colour, optional electron scattering and a photon ring gain.
- **Scene**: a nearby sun, a companion star, a primitive or imported mesh object (.obj, .gltf or .glb, geometry only).
- **Sky**: a procedural sky (stars, galaxy glow, dust, nebulae), a loaded texture (equirectangular or cubemap faces), or the opt-in physical starfield: every point is a star at a real distance from a seeded galaxy model with 3D dust, at physical brightness. Enable it with "Physical starfield" on the Sky page of the Adjustments panel (procedural sky must be on), or with `"skyStarfield": true` in a scenario or timeline key.
- **Camera and flight**: orbit and free-fly cameras, a flight mode (thrusters, brake, stabilised RCS) where the camera is a ship with its own 4-velocity and a cockpit HUD (speed in c, acceleration and tidal acceleration in g).
- **Timeline**: keyframed camera and parameter animation saved as JSON, rendered interactively or headless as an EXR sequence.
- **VR**: SteamVR headsets through OpenVR, plus a simulated headset for development.
- **Post-processing**: ACES / AgX / Reinhard tonemapping, lens-PSF bloom, diffraction spikes, lens flare and ghosts, grain, lens dirt, a VHS tape simulation and simulated camera failures. One grade, run on the CPU for exports (the app's render mode and the `PostProcessor` CLI) and on the GPU for the live preview and VR.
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

- A GPU with Vulkan 1.3 and the `shaderFloat64` and `shaderInt64` features.
- Windows with Visual Studio 2026, or Linux (CI builds on Ubuntu 24.04).
- CMake 3.25 or newer, the [Vulkan SDK](https://vulkan.lunarg.com/) (for DXC, which compiles the HLSL to SPIR-V), and [vcpkg](https://vcpkg.io/) with `VCPKG_ROOT` set.
- CUDA is optional and only used by the ParticleLab tool.

Details, Linux packages and pitfalls: [Building](docs/Building.md).

## Quick start

```
cmake --preset default
cmake --build build --config Release --parallel
cd build/bin/Release                    # build/bin with a single-config generator

BlackHoleRenderer                       # opens on the main menu
BlackHoleRenderer --render-still out.exr --size 1920x1080   # headless final still
PostProcessor out.exr out_graded.exr --png out.png          # tone-mapped PNG
```

Run the programs from their bin directory: shaders are loaded from `Shaders/` relative to the working directory. All switches, the GUI and key bindings are in [Running](docs/Running.md); headless stills and sequences in [Headless Rendering](docs/Headless-Rendering.md); `BHR_*` environment variables in [Environment Variables](docs/Environment-Variables.md).

Programs built: `BlackHoleRenderer` (the app), `PostProcessor` (grades EXRs), `FlareLab` (lens-flare tuning), `ParticleLab` (GR particle simulator), `SkyPreview` (sky look-dev) and `BlackHoleTests`.

## Tests

```
ctest --test-dir build -C Release --output-on-failure
```

One GoogleTest executable, `BlackHoleTests`, with CPU suites and GPU suites that run the shipped HLSL on Vulkan (skipped without an fp64-capable device). See [Testing](docs/Testing.md).

## Repository layout

```
Source/                   C++ modules (App, BlackHole, Progressive, Renderer, Physics, Sky, VR, UI, ...)
Shaders/                  HLSL compute shaders (BlackHole, Progressive, FlatSpace, Composite, Post, Tests, ...)
Tests/                    GoogleTest suites and the GPU shader harness
Assets/                   runtime assets (menu art, scenes, configs, benchmarks, textures)
cmake/                    shader compilation and shared target helpers
vcpkg-overlay/            local vcpkg port overrides
docs/                     user and developer documentation
```

## Documentation

- [Home](docs/Home.md)
- [Building](docs/Building.md), [Running](docs/Running.md), [Headless Rendering](docs/Headless-Rendering.md)
- [Timeline](docs/Timeline.md), [Flight Mode](docs/Flight-Mode.md), [VR](docs/VR.md)
- [Sky and Starfield](docs/Sky-and-Starfield.md), [Post-Processing](docs/Post-Processing.md), [VHS](docs/VHS.md)
- [Physics](docs/Physics.md), [Architecture](docs/Architecture.md), [Shader Conventions](docs/Shader-Conventions.md), [Testing](docs/Testing.md)
- [Environment Variables](docs/Environment-Variables.md), [FAQ](docs/FAQ.md)
- [Contributing](CONTRIBUTING.md), [AGENTS.md](AGENTS.md) (guide for coding agents)

## License

GNU General Public License v3.0. See [LICENSE](LICENSE).

Release packages include third-party notices in `licenses/<port>.txt` for the vcpkg
dependencies, including GLFW, GLM, Dear ImGui, ImPlot, FreeType, OpenVR, Native File
Dialog Extended, Vulkan Memory Allocator, vk-bootstrap, SPIRV-Reflect, fmt, spdlog,
nlohmann/json, CLI11, TinyGLTF, stb, OpenEXR, Imath, libpng, TIFF, JPEG XL and their
dependencies. AVIF builds also include notices for libavif and its codec dependencies.
