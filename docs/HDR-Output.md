# HDR output

The window today presents an 8-bit sRGB swapchain (`B8G8R8A8_SRGB`), and the
[output dither](Running.md#output-dither) hides the steps of that rounding. Dither only
turns the steps into grain; a deeper swapchain (10-bit, fp16, or HDR) removes them. This
page describes the first part of that work, which is in the code now: **detecting the
monitor** and **deciding the output mode**. Nothing consumes the decision yet; the
swapchain, the tone mapping and the UI are unchanged.

## When the output is HDR

- **The live window** is HDR only when the monitor it is on has HDR active (Windows
  "Use HDR" on, so detection reports `HDR active: yes`). Everywhere else it stays SDR, but
  with the deepest SDR swapchain the surface offers (10-bit, then fp16); 8-bit sRGB is the
  last fallback.
- **A full EXR render** (`--render-still`, `--render-sequence`, saved renders) is always
  scene-linear HDR by nature: no tone map, no swapchain. It does not depend on the display
  or on any HDR setting, and headless renders never query the monitor at all (no DXGI
  calls on that path).

## Detection

`Source/Platform/DisplayInfo.{h,cpp}` asks the OS about each monitor; on Windows:

1. DXGI (`CreateDXGIFactory1`, every adapter and output). `IDXGIOutput6::GetDesc1` gives
   the colour space the compositor uses for the output (`RGB_FULL_G2084_NONE_P2020`
   means HDR is on; `G22_NONE_P709` is SDR, including advanced-colour SDR), the peak,
   full-frame peak and minimum luminance (EDID values, often optimistic), the bits per
   colour and the desktop rectangle.
2. DisplayConfig (`QueryDisplayConfig` plus `DisplayConfigGetDeviceInfo`), matched to the
   DXGI output by GDI device name: the monitor's name, the SDR white level (the "SDR
   content brightness" slider; nits = `SDRWhiteLevel` / 1000 x 80) and the advanced colour
   state.
3. The window's monitor is the one Windows assigns it to (`MonitorFromWindow`); else the
   one holding the window's centre, else the one it overlaps most.

The Vulkan surface format list is not used to tell whether HDR is on: some drivers list
the HDR pairs with HDR off. It only says which modes can be built.

Every failure (no outputs on a headless machine, an old Windows, a failing call) logs one
warning and reports the display as unknown, which counts as SDR. Other platforms report
nothing yet.

Check what your monitors report with `BlackHoleRenderer --display-info` (no window, no
Vulkan; see [Running](Running.md)).

## Output mode decision

`ChooseOutputMode` (`Source/Platform/OutputMode.h`) is a pure function of the setting,
the detected display and the surface's format / colour space pairs:

| Setting | HDR active | Result |
|---|---|---|
| `auto` (default) | yes | scRGB fp16 (`R16G16B16A16_SFLOAT`, `EXTENDED_SRGB_LINEAR`) if listed, else HDR10 (`A2B10G10R10_UNORM`, `HDR10_ST2084`), else the SDR choice |
| `auto` | no or unknown | the SDR choice: 10-bit sRGB (`A2B10G10R10_UNORM`, `SRGB_NONLINEAR`), else fp16 sRGB, else 8-bit `B8G8R8A8_SRGB` |
| `sdr` | any | the SDR choice |
| `sdr8` | any | 8-bit `B8G8R8A8_SRGB` (the historical swapchain, for comparisons) |
| `scrgb`, `hdr10` | yes | that mode if listed, else the other HDR mode, else the SDR choice |
| `scrgb`, `hdr10` | no or unknown | the SDR choice, with the reason in the log |

Each result carries a reason string for the log. `OutputModeHysteresis` is the flap
guard: a changed result has to be seen twice in a row before it replaces the current one,
so dragging the window across a monitor edge does not switch back and forth. The tests
(`Tests/TestOutputMode.cpp`) cover every row, every subset of the format list, the
hysteresis and the window-to-monitor match.

## Swapchain modes

The renderer creates the swapchain in the chosen pair (`Source/Renderer/RendererOutput.cpp`,
`Swapchain::Recreate`), with `VK_EXT_swapchain_colorspace` enabled when the instance lists
it (`VulkanContext`), else only `SRGB_NONLINEAR` pairs are used. Every mode but 8-bit:

- The frame's picture is blitted into an `R16G16B16A16_SFLOAT` compose image instead of
  the swapchain, and ImGui draws into a UI layer whose format is fixed for the run
  (`B8G8R8A8_SRGB`, so a mode switch never rebuilds the ImGui pipeline).
- At `EndFrame` the encode pass (`Source/Renderer/OutputEncodePass.*`,
  `Shaders/Composite/OutputEncode.hlsl`) composes the UI over the picture in nits (picture
  white = paper white, UI white = paper white x "UI white") and encodes for the swapchain:
  sRGB for the deeper SDR modes, scRGB (1.0 = 80 nits) for fp16 HDR, Rec.2020 + PQ for
  HDR10. The 10-bit variant (`OutputEncode10.hlsl`) rounds each channel to its code
  explicitly, since GPUs truncate float to UNORM. The result is copied into the swapchain.
- HDR10 sets `VK_EXT_hdr_metadata` when the device lists it: Rec.2020 primaries, D65, max
  luminance = peak (else 1000 nits), MaxFALL = paper white.

The 8-bit mode keeps the old path exactly: no compose image, ImGui straight into the
swapchain, no encode dispatch. The encode math is a shared C++/HLSL header
(`Shaders/Post/PostDisplayEncode.hlsli`, `Source/PostProcessCore/DisplayEncode.h`) with
golden PQ codes in `Tests/TestDisplayEncode.cpp` and the GPU pass checked against it in
`Tests/TestGpuDisplay.cpp`.

If creating the swapchain in a deeper mode fails, the renderer logs it, goes back to
8-bit and stays there for the session.

## In the app

About once a second (and at once when the setting changes) the app queries the window's
monitor, runs `ChooseOutputMode` and hands a result that held for two polls to the
renderer, which recreates the swapchain at the next frame (`Source/App/Frame/DisplayOutput.*`).
Each switch is logged ("Display: <monitor> -> <mode> (<reason>)" and the swapchain's
format and colour space). Scripted and headless runs (`--render-still`, `--render-sequence`,
`BHR_SHOT`) never query the monitor and keep the 8-bit swapchain; saved EXR files never
depend on the output mode. While VR is on the desktop window uses the 8-bit mode; the VR
eyes are always 8-bit sRGB (OpenVR has no HDR output).

Settings (Adjustments, Renderer group, Display section; `display.*` in
`user/settings.json`):

| Setting | Key | Default | Meaning |
|---|---|---|---|
| Output | `hdrMode` | `auto` | `auto`, `sdr`, `sdr8`, `scrgb`, `hdr10` (table above). `BHR_HDR` overrides it. |
| Paper white | `paperWhite` | 0 | Nits of picture white in HDR; 0 = the Windows SDR content brightness, else 80. `BHR_PAPER_WHITE`. |
| Peak | `peakNits` | 0 | Peak for the HDR10 metadata; 0 = what the monitor reports. `BHR_PEAK_NITS`. |
| UI white | `uiWhite` | 1 | Panels and HUD brightness relative to paper white (0.25..4). |
| Dither mode | `ditherMode` | `auto` | `auto`: the output dither runs on 8-bit outputs only (the 8-bit swapchain, the VR eyes); `on`, `off`. |

The section shows the detected monitor (name, Windows HDR, bits per colour, reported peak
and SDR white), the mode in use and the reason for it. The stats overlay shows the output
on one line.

## Highlights above paper white

On an HDR output the headroom H = peak / paper white (the peak setting or what the monitor
reports, over the paper white; 1 when the peak is unknown, in SDR modes and in VR) replaces
the 1 of the tone map, so highlights rise above picture white instead of clipping at it:

- the live preview and sky-only frames: the display pass rolls off with x / (1 + x / H);
- the full render's composite (`Composite/Tonemap.hlsl`): the same curve;
- the post chains and the CPU grade: Reinhard uses the same curve; ACES and AgX keep their
  look and, above their own shoulder, follow it too (the larger of the two); "None" has no
  curve and is unchanged. The camera styles stay display-referred and clip at paper white;
- saved EXR files, `--render-still`, `--render-sequence` and `BHR_SHOT` never see it (H = 1,
  the monitor is not queried), and with H = 1 every path is bit-identical to before.

The value is `DisplayOutputState::headroom`, set each frame by `UpdateDisplayOutput` and
handed to the tile renderer (`SetDisplayHeadroom`), the post settings
(`PostProcessSettings::displayHeadroom`, never saved) and the display pass.

## Not implemented yet

- Other platforms than Windows report no display, so they get the deepest SDR swapchain.

## Checklist (HDR monitor, by hand)

Windows HDR on for the monitor; note the "SDR content brightness" slider.

1. Start the app and read the log: the monitor name, HDR on, the SDR white (the slider's
   value in nits), the peak, the chosen mode and the swapchain's format and colour space.
   `--display-info` prints the same without a window.
2. Output auto gives scRGB fp16. The HUD and the menus look as bright and coloured as the
   other desktop windows. Text has no fringes; panel edges look as in SDR.
3. The picture matches `BHR_HDR=sdr8` in the shadows and midtones, and the disk, the
   photon ring and the bright stars are visibly brighter than paper white (up to the peak,
   without clipping to a flat colour). The dark sky gradients and bloom edges show no steps
   and no dither grain (dither mode auto is off here). Raise the peak (`BHR_PEAK_NITS`) or
   lower the paper white and the highlights gain room.
4. `BHR_HDR=hdr10`: the same picture as scRGB. Check windowed and borderless full screen.
5. Turn Windows HDR off while the app runs: within about 2 s it switches to SDR 10-bit
   without a crash. Turn it back on: it returns to HDR.
6. Move the "SDR content brightness" slider: the picture and the UI follow within about
   2 s. Drag the window to another monitor: the mode and paper white follow.
7. Paper white and UI white sliders change the brightness of the picture and the UI.
8. Post FX on: bloom, flare, grain and the camera styles look as in SDR.
9. VR (if used): the headset looks as before; the desktop window is 8-bit while VR is on.
10. Sleep and resume, monitor off and on, with the app open: no device lost, the mode is
    detected again.
