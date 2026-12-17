# BlackHole Renderer

A physically based renderer for a spinning (Kerr) black hole. Light rays are traced as
null geodesics through curved spacetime on the GPU, so lensing, the shadow, the photon
rings and the Doppler and gravitational shifts of the accretion disk come out of the
geometry rather than being painted on.

It is a standalone C++20 / Vulkan 1.3 application with
HLSL compute shaders (compiled to SPIR-V by DXC). It works in ingoing Cartesian Kerr-Schild
coordinates with the spin along +Z. The full render traces in double precision (fp64); the
realtime preview and VR trace in single precision (fp32).

## What it does

- Realtime progressive preview you can orbit or fly through, plus a full-quality
  supersampled render of any view, written as a linear multi-layer EXR with data layers
  (hit mask, step count, closest approach, samples, escape direction) and a JSON
  metadata block.
- Thin or volumetric accretion disk, a nearby sun, a companion star, a solid scene object
  (primitive or imported mesh), and a procedural sky, a loaded sky texture, or an opt-in
  physical starfield.
- Keyframed camera timelines rendered to EXR sequences, from the GUI or headless from the
  command line.
- An opt-in flight mode with relativistic thrust and, optionally, the hole's gravity acting
  on the ship.
- VR through SteamVR (OpenVR).
- Post-processing (tone map, bloom, lens flare, grain, camera realism, VHS tape) that never
  modifies the raw render.

## Pages

Getting started
- [Building](Building.md): requirements, vcpkg, presets, Windows and Linux builds.
- [Running](Running.md): launching, the main menu, the GUI, key bindings, render modes.
- [FAQ](FAQ.md): common problems and their causes.

Using
- [Headless rendering](Headless-Rendering.md): `--render-still`, `--render-sequence`, output files.
- [Timeline](Timeline.md): keyframes, the timeline JSON format, sequence renders.
- [Flight mode](Flight-Mode.md): thrusters, stabilised RCS, gravity on the ship, the HUD.
- [VR](VR.md): SteamVR, the frame-rate governor, controllers.
- [Sky and starfield](Sky-and-Starfield.md): procedural sky, sky textures, the physical starfield.
- [Atmosphere](Atmosphere.md): the planet atmosphere model and its spectral CPU reference.
- [Image export](Image-Export.md): the EXR layout (beauty and data parts), metadata, inspecting a file.
- [Post-processing](Post-Processing.md): live post FX, the render-mode grade, the PostProcessor CLI, camera stress effects, FlareLab.
- [VHS](VHS.md): the VHS tape simulation (formats, speeds, wear, what is simulated).
- [Environment variables](Environment-Variables.md): every `BHR_*` switch.

Technical
- [Physics](Physics.md): the spacetime, the integrator, the disk and shading model.
- [Architecture](Architecture.md): libraries, renderers and how a frame is built.
- [Shader conventions](Shader-Conventions.md): compiling, bindings, precision, code shared with C++ and HLSL pitfalls.
- [Testing](Testing.md): the GTest suite, the GPU shader harness and the GPU post tests.

## License

GPL v3 (see `LICENSE` at the repository root).
