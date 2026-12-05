# WLED Screen Capture

A lightweight, native Windows screen capture app for ambient lighting, built with C++20, Direct3D 11, and [Slint](https://slint.dev).

**WLED Screen Capture** streams ambient lighting **directly to [WLED](https://kno.wled.ge) controllers over DDP** with built-in LED layout mapping and color calibration (no separate server required), and also supports streaming captured frames to a **[Hyperion](https://github.com/hyperion-project/hyperion.ng)** server over FlatBuffers.

![WLED Screen Capture — Live Stage & Capture Inspector](screenshots/capture.png)

## Features

- **Direct WLED output (DDP):** Computes LED colors locally and streams over UDP port `4048` with automatic device detection, live layout/color editing, and clean state restoration on stop.
- **Hyperion output (FlatBuffers):** Streams downscaled frames directly to any Hyperion server with configurable host, port, and priority.
- **Fast GPU capture:** Uses DXGI Desktop Duplication on each display's owning GPU adapter (multi-monitor and hybrid/multi-GPU friendly) with single-pass GPU rotation and area-filtered downscaling.
- **HDR support:** Captures HDR desktops as FP16 scRGB and tone-maps them to SDR using the display's SDR white level.
- **Black bar removal:** Automatically detects and crops letterbox and pillarbox bars with stability filtering to prevent flickering during dark scenes, fades, or subtitles.
- **Live Stage UI:** Real-time preview bezel with toggleable LED overlay, LED numbering, real-scale aspect ratio, and live telemetry (frame rate, processing time, bandwidth, and output).
- **Tray & power integration:** Runs quietly in the system tray with options to launch with Windows, start capture on launch, and pause when the workstation is locked or asleep.

## Screenshots

| Output Mode (WLED / Hyperion) | LED Layout & Frame Preview |
| :---: | :---: |
| ![Output tab](screenshots/output.png) | ![LED layout tab](screenshots/leds.png) |

| Color Calibration | Application Settings |
| :---: | :---: |
| ![Color calibration tab](screenshots/color.png) | ![Application settings](screenshots/settings.png) |

## Output Modes

Select your target on the **Output** tab:

### WLED (Direct via DDP)

Streams directly to a WLED controller without needing an intermediate server. Selecting WLED enables the **LEDs** and **Color** inspector tabs:

- **Device detection:** Enter the WLED IP address or hostname and click **Detect** to query `/json/info` for the device name, firmware version, and LED count. If no layout is configured yet, a 16:9 starter layout is generated automatically.
- **LED layout (`LEDs` tab):** Configure top, bottom, left, and right LED counts, gap length and position, input position, and strip direction. Expand **Advanced** for horizontal/vertical depth, overlap, edge gap, and corner coordinates. The Live Stage previews each LED zone in real time and flags count mismatches against the detected strip.
- **Color calibration (`Color` tab):**
  - Choose from multiple pixel-to-LED mapping modes and optional reduced pixel processing.
  - Create one or more calibration profiles targeting `*` or specific LED ranges (e.g., `0-36,76-112`), where later profiles override earlier ones on overlapping LEDs.
  - Tune 7-point color balance (white, red, green, blue, cyan, magenta, yellow), saturation and brightness gain (OkHSV), color temperature, per-channel gamma, brightness and compensation, backlight threshold, and turn-on/turn-off luminance hysteresis.
- **Realtime streaming:** Sends RGB frames over [DDP](http://www.3waylabs.com/ddp/) (UDP `4048`) with a 1 s keep-alive to hold WLED in realtime mode.
  - Layout and calibration edits apply immediately without reconnecting.
  - Optionally sets WLED master brightness to 100% while capturing so brightness can be controlled from calibration profiles.
  - When capture stops, WLED exits realtime mode and its previous power state and brightness are restored.

### Hyperion (FlatBuffers)

Streams the downscaled screen image directly to a Hyperion server over TCP using the FlatBuffers protocol:

- Configure **Host**, **Port**, and **Priority** on the **Output** tab.
- Automatically reconnects with backoff if the server restarts or becomes temporarily unreachable.
- Clears the Hyperion priority when capture stops or pauses.

## How Capture Works

1. **Desktop duplication:** A D3D11 device is created on the adapter that owns each selected display, supporting multi-GPU and hybrid laptop setups. HDR surfaces are tone-mapped to SDR on the GPU.
2. **Single-pass GPU downscaling:** Rotated displays are oriented upright and area-filtered down to the target resolution in one GPU pass, keeping CPU readback tiny.
3. **Black bar detection:** Letterbox and pillarbox bars are detected on the downscaled frame and cropped only once stable, then stretched to fill the display slot.
4. **Low-overhead delivery:** Captured frames are handed to the network thread via a triple buffer, so slow networks drop stale frames instead of queuing latency. Frames are only transmitted when the screen changes (plus a 1 s keep-alive), and preview copies are skipped while the window is hidden or minimized.

## Reliability

- **Secure desktop & UAC:** Recovers automatically from UAC prompts, Ctrl+Alt+Del, and the lock screen while holding the last frame.
- **Display & driver changes:** Rebuilds the capture pipeline on resolution, rotation, HDR, monitor hot-plug, exclusive fullscreen, or GPU driver reset (TDR) events.
- **Sleep & lock:** Pauses capture on system sleep/resume (and optionally on workstation lock) and restores device state cleanly.
- **Persistent display selection:** Remembers monitors by device path so selections survive reboots and port changes.

## Building from Source

### Requirements

- Windows 10 (1803 or newer) or Windows 11
- Visual Studio with the **Desktop development with C++** workload (CMake included)
- Internet access on the first configure (CMake automatically downloads the Slint C++ SDK and `ok_color.h` into `third_party/` with SHA-256 verification)

### Quick Build

Run the build script to download dependencies (if needed), configure, compile a Release build, run self-tests, and collect the runnable binaries into `dist\`:

```powershell
.\build.ps1
```

### Manual CMake Build

```powershell
cmake --preset vs
cmake --build build --config Release --parallel
```

The executable and `slint_cpp.dll` are placed in `build\Release\`.

### Running Tests

Self-tests cover protocol encoding, display layout math, black bar detection, resampling, LED layout/mapping, color calibration, and DDP packet generation:

```powershell
ctest --test-dir build -C Release --output-on-failure
```

## Configuration & Logs

Settings (`settings.ini`) and application logs are stored in `%APPDATA%\WLEDScreenCap`.
