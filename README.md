# USB Cam Studio

**Free, open-source, ultra-low-latency, 100% offline Android-to-Windows USB webcam software** built for **Streamlabs Desktop**, **OBS Studio**, **Google Meet**, **Zoom**, and **Microsoft Teams**.

A project by **[TEB Innovations](https://tebinnovations.in)** (`tebinnovations.in`).

No Wi-Fi needed. No cloud servers. No telemetry. No ads, subscriptions, or watermarks.

**Website:** [agney628-teb.github.io/usb-cam-studio](https://agney628-teb.github.io/usb-cam-studio/)

---

## Download & Install (Windows 10 / 11 x64)

1. Go to **[Releases → Latest](https://github.com/agney628-teb/usb-cam-studio/releases/latest)**.
2. Download **`UsbCamStudio-Setup-1.0.0.exe`** (Windows installer — includes the desktop app, native video engine, DirectShow virtual camera, bundled ADB platform-tools, and the Android companion APK).
3. Run the installer. *(Since this is an independent open-source release without a paid code-signing certificate, Windows SmartScreen may show a prompt — click **More info → Run anyway** if you trust this repo.)*
4. *(Optional standalone APK)* **`UsbCamStudio.apk`** is also attached to the Release for Android 8.0+.

---

## Quick Start (3 Minutes)

1. **Enable USB Debugging on your Android phone**:
   - Open **Settings → About phone** → tap **Build number** 7 times.
   - Open **Developer options** → enable **USB debugging**.
   - *(Xiaomi/Redmi/POCO: also enable **Install via USB** if installing the APK from Windows.)*
2. **Connect via USB data cable** and open **USB Cam Studio** on Windows.
   - Tap **Allow** on the USB debugging prompt on your phone.
   - Click **Install Android App (APK)** (requires your approval) if not already installed.
   - Click **Start Camera**.
3. **Add to Streamlabs Desktop / OBS Studio**:
   - Add Source → **Video Capture Device** → select **`USB Cam Studio Virtual Camera`**.
   - Recommended settings: `1280×720`, `30 FPS`, Video Format **`NV12`**, **Buffering → Disable**.

> Tip: Uncheck **Show Preview** in USB Cam Studio while streaming in Streamlabs/OBS to save CPU and RAM — the virtual camera stays live in the background (and when minimized to the system tray).

---

## Features

- **Ultra-low-latency pipeline**: Android Camera2 → Hardware MediaCodec H.264 (zero B-frames) → ADB USB tunnel (`TCP_NODELAY`) → Windows Media Foundation D3D11/DXVA hardware decode (with automatic software fallback) → triple-buffered NV12 shared memory → pure-COM DirectShow virtual camera (`USB Cam Studio Virtual Camera`).
- **Native UVC detection**: Detects Android 14+ phones in native USB Webcam (UVC) mode and alerts you so you can use them directly when supported.
- **Resolutions & Modes**: `640×480`, `1280×720`, `1920×1080` at `24` / `30` / `60 FPS` with **Ultra Low Latency**, **Balanced**, and **High Quality** modes.
- **Camera Controls**: Front/rear switch, autofocus / manual focus, exposure, white balance, zoom, flashlight/torch, brightness, contrast, H/V flip, and `0°` / `90°` / `180°` / `270°` rotation.
- **Real Telemetry**: Measured FPS, NTP-style `PING`/`PONG` estimated pipeline latency, bitrate, dropped frames, process CPU%, RAM MB, HW/SW decoder info, phone battery & temperature warnings.
- **Privacy & Security**: 100% local `127.0.0.1:27189` USB tunnel; visible Android foreground service notification; never activates the camera secretly.

---

## Measured Benchmarks

Tested on **Windows 11 x64 (`i5-10210U`, 7.8 GB RAM, Intel UHD Graphics)** with **Xiaomi 2201116SI (Android 11)**:

| Mode | FPS | Pipeline Latency | Decode Time | Dropped |
|---|---|---|---|---|
| **720p30 Ultra Low Latency (3.6 Mbps)** | **29.3–31.0 FPS** | **20.6–23.6 ms** | 18.3–19.8 ms | **0** |
| **1080p30 Ultra Low Latency (5.5 Mbps)** | 26.6–27.2 FPS | 56.5–62.0 ms | 36.6–43.7 ms | 8–13 / 3 s |

See [BENCHMARK_METHODOLOGY.md](docs/BENCHMARK_METHODOLOGY.md) for the exact measurement method and hardware notes.

---

## Build from Source

### Prerequisites
- **.NET 8 SDK** (Windows x64)
- **MinGW-w64 UCRT (`g++`)** (or MSVC + CMake via `src/native/CMakeLists.txt`)
- **JDK 17**, **Gradle 8.9+**, and **Android SDK** (`platform 34`, `build-tools 34.0.0`)
- **Inno Setup 6** (for the installer)

Set `JAVA_HOME` and `ANDROID_HOME` (or let `scripts/build_android.ps1` pick them up automatically), then run:

```powershell
# Automated full build (APK + Native DLLs + Windows App + Installer)
.\scripts\build_all.ps1
```

Or build individual targets:

```powershell
.\scripts\build_android.ps1
.\scripts\build_native.ps1
.\scripts\build_windows.ps1
.\scripts\build_installer.ps1
```

---

## Documentation

- [Architecture & Binary Protocol](docs/ARCHITECTURE.md)
- [Streamlabs OBS & OBS Studio Setup Guide](docs/STREAMLABS_OBS_GUIDE.md)
- [Troubleshooting Guide](docs/TROUBLESHOOTING.md)
- [Latency Methodology & Benchmarks](docs/BENCHMARK_METHODOLOGY.md)
- [Windows 11 Media Foundation Virtual Camera Notes](src/native/vcam/mf_vcam_notes.md)
- [Third-Party Notices & Licenses](docs/THIRD_PARTY_NOTICES.md)

## License

MIT License — see [LICENSE](LICENSE).
