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

## Not implemented yet

- Creating the swapchain in the chosen mode (it stays `B8G8R8A8_SRGB`).
- HDR tone mapping to the display's peak, paper white from the SDR white level, the UI
  layer composed at paper white, HDR10 metadata.
- A setting or environment variable for the mode, and runtime logging of detection
  changes (nothing polls the display while the app runs yet).
- VR stays SDR: OpenVR has no HDR output.
