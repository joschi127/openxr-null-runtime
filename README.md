# openxr-null-runtime

A lightweight, dependency-free headless OpenXR 1.0 runtime for Windows (`x64` and `x86`), designed for automated testing, CI pipelines, and VR mod/engine development without a headset or VR software installed.

## Features

- **Graphics APIs:**
  - Direct3D 12 (`XR_KHR_D3D12_enable`, including texture arrays)
  - Direct3D 11 (`XR_KHR_D3D11_enable`, including texture arrays)
  - Vulkan (`XR_KHR_vulkan_enable` and `XR_KHR_vulkan_enable2`)
  - Headless without a graphics device (`XR_MND_headless`)
- **Extensions:**
  - `XR_KHR_composition_layer_depth`
  - `XR_KHR_visibility_mask`
  - `XR_KHR_win32_convert_performance_counter_time`
- **Full OpenXR 1.0 session & frame loop:**
  - `VIEW`, `LOCAL`, and `STAGE` reference spaces + action spaces
  - Configurable eye resolution, refresh rate (or unpaced `0` Hz for benchmarking), IPD, and symmetric or asymmetric per-eye FOVs
  - Strict handle validation, swapchain acquire/wait/release state machine, delayed retired-image destruction, and `maxLayerCount` enforcement
  - Simulated headset sleep / disconnect (`OXR_NULL_AWAY`) for testing `XR_SESSION_STATE_LOSS_PENDING`, `XR_ERROR_SESSION_LOST`, and `XR_ERROR_INSTANCE_LOST` recovery
  - **Dynamic input control:** Drive head/hand poses (`pos`/`rot`/`quat`) and OpenXR action states (`bool`/`float`/`vec2`/`active`) at runtime via a control file (`OXR_NULL_CONTROL`) and/or a Windows named pipe (`OXR_NULL_PIPE`)
  - **GPU frame readback (PNG):** Capture submitted stereo projection or quad swapchain frames on demand (`capture [prefix]`) or every N frames (`OXR_NULL_CAPTURE_EVERY`) to PNG files on D3D12, D3D11, and Vulkan (zero overhead when disabled)
- **Zero external runtime dependencies:** No SteamVR, Meta XR Simulator, or system registry changes required — select it per process via `XR_RUNTIME_JSON`.

## Configuration (Environment Variables)

All settings are optional and read from the target process's environment when `xrCreateInstance` is called:

| Variable | Default | Description |
|---|---|---|
| `OXR_NULL_SIZE` | `2292x1884` | Recommended per-eye swapchain resolution (`WxH`, 16..8192) |
| `OXR_NULL_RATE` | `90` | Frame pacing rate in Hz (`0` disables pacing) |
| `OXR_NULL_LAYERS` | `16` | `maxLayerCount` reported and enforced (1..64) |
| `OXR_NULL_IPD` | `64` | Interpupillary distance in millimeters (40..90) |
| `OXR_NULL_FOV` | `-45.84,45.84,48.70,-51.57` | FOV in degrees: 4 values (`left,right,up,down` for both eyes) or 8 values (`l0,r0,u0,d0,l1,r1,u1,d1` for asymmetric per-eye FOVs) |
| `OXR_NULL_SYSTEM_NAME` | `OpenXR Null Headset` | System name returned by `xrGetSystemProperties` |
| `OXR_NULL_LOG` | *(disabled)* | File path to append runtime lifecycle and periodic frame logs |
| `OXR_NULL_AWAY` | *(disabled)* | File path that simulates headset disconnect while the file exists (`session`, `instance`, or `silent`) |
| `OXR_NULL_CONTROL` | *(disabled)* | Path to a line-based control file polled on modification for dynamic poses, actions, and captures |
| `OXR_NULL_PIPE` | *(disabled)* | Windows named pipe path (e.g. `\\.\pipe\openxr_null`) accepting the same line-based control commands |
| `OXR_NULL_CAPTURE_DIR` | *(disabled)* | Output directory for captured PNG frames (`<prefix>_f<frame>_eye0.png` / `_eye1.png` / `_quad.png`) |
| `OXR_NULL_CAPTURE_EVERY` | `0` | Automatically capture every N submitted frames (`0` = on-demand via `capture` command only) |

### Control Protocol (`OXR_NULL_CONTROL` / `OXR_NULL_PIPE`)

One command per line (`#` starts a comment):

```text
head pos <x> <y> <z>
head rot <yaw_deg> <pitch_deg> [roll_deg]
head quat <x> <y> <z> <w>
head reset

hand left|right pos <x> <y> <z>
hand left|right rot <yaw_deg> <pitch_deg> [roll_deg]
hand left|right quat <x> <y> <z> <w>
hand left|right reset

action bool <action_name> <0|1>
action float <action_name> <value>
action vec2 <action_name> <x> <y>
action active <action_name> <0|1>

capture [prefix]
reset
```

See [examples/control_demo.py](examples/control_demo.py) for a dependency-free Python example driving poses, actions, yaw sweeps, and captures over either `OXR_NULL_PIPE` or `OXR_NULL_CONTROL`.

## Building

Requires CMake 3.21+ and Visual Studio (MSVC) on Windows:

```powershell
# 64-bit
cmake --preset x64
cmake --build --preset x64-release
ctest --preset x64-release

# 32-bit
cmake --preset x86
cmake --build --preset x86-release
ctest --preset x86-release
```

Build outputs are placed in `build/x64/Release/` and `build/x86/Release/`, each containing `openxr_null_runtime.dll` and its matching `openxr_null_runtime.json` manifest.

## Usage

Point the OpenXR loader of any process at the manifest without modifying the system's active OpenXR runtime:

```powershell
$env:XR_RUNTIME_JSON = "C:\path\to\openxr-null-runtime\build\x64\Release\openxr_null_runtime.json"
.\your_openxr_app.exe
```

You can verify loader compatibility with the included `loader_probe` tool:

```powershell
.\build\x64\Release\loader_probe.exe path\to\openxr_loader.dll
```

## License

MIT License — see [LICENSE](LICENSE).

Vendored Khronos OpenXR and Vulkan headers in `external/` are licensed under Apache-2.0 OR MIT (see `external/openxr/LICENSE` and `external/vulkan/LICENSE.md`).
