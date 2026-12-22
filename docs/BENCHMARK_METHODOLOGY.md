# Latency Measurement Methodology & Verification Report

## 1. Measurement Methodology (Real Hardware End-to-End)

USB Cam Studio implements **NTP-style minimum-RTT clock synchronization** between Windows and Android:
1. Every 500 ms, Windows sends `PKT_PING` carrying `t1` (`QueryPerformanceCounter` in microseconds).
2. Android replies immediately with `PKT_PONG` echoing `t1` and attaching `tDev = SystemClock.elapsedRealtimeNanos() / 1000`.
3. Windows computes `rtt = t2 - t1` and updates the clock offset using minimum-RTT samples (`offset = tDev - (t1 + rtt / 2)`), eliminating asymmetric USB jitter bias.
4. Every encoded H.264 packet carries its real capture timestamp `frameTsUs` in Android's `elapsedRealtime` domain.
5. On decode completion on Windows (`hostNowUs`), the live **Monitor** tab reports:
   ```
   Estimated Pipeline Latency (ms) = (hostNowUs + offset - frameTsUs) / 1000.0
   ```

### Recommended External Glass-to-Glass Test
To independently verify true glass-to-glass latency (including smartphone sensor exposure and monitor refresh):
1. Display a millisecond stopwatch (`time.is` or a local high-refresh JS counter) on a PC monitor.
2. Point the Android camera at the monitor while displaying the **USB Cam Studio** (or Streamlabs OBS) preview beside the stopwatch.
3. Capture a photograph (1/500 s or faster shutter) showing both the original timer and the virtual camera preview.
4. Subtract the displayed timestamps: `Δt = t_source - t_preview`.

## 2. Environment & Test Status (Honest Report)

> **Important**: No results below are simulated or fabricated. Tests that require unavailable physical hardware or third-party GUI apps are explicitly marked as **NOT TESTED (Blocker)**.

| Component / Test | Status | Notes |
|---|---|---|
| Build machine | Windows 11 Pro x64 (`10.0.26300`), Intel Core i5-10210U (4C/8T), 7.8 GB RAM, Intel UHD Graphics | Target low-to-mid-spec laptop confirmed |
| Native DLL dependency check (`objdump -p`) | **PASS** | Zero MinGW runtime DLLs (`libwinpthread-1.dll`, `libstdc++`, `libgcc` statically linked). Only built-in Windows OS DLLs imported |
| DirectShow VCam registration (per-user `HKCU`, no admin) | **PASS** | `regsvr32 /s /n /i:user UsbCamStudioVCam.dll` succeeded cleanly |
| DirectShow `ICreateDevEnum` enumeration & COM caps | **PASS** | Found `[1] USB Cam Studio Virtual Camera`, `PIN_CATEGORY_CAPTURE = YES`, `IAMStreamConfig` = 27 capability entries (128-byte `VIDEO_STREAM_CONFIG_CAPS`), negotiated `1280x720` NV12 (12 bpp, `1,382,400` bytes/frame) |
| DirectShow standby frame capture (`vcam_probe.exe`) | **PASS** | Captured 19/19 non-zero frames in 0.64 s (**29.8 FPS** steady pacing) |
| Cross-process shared memory IPC → DirectShow capture (`vcam_probe.exe --test-shm`) | **PASS** | Captured 68/68 non-zero frames in 0.62 s (**109.8 FPS** burst throughput capacity) |
| Windows desktop app launch smoke test (`UsbCamStudio.exe`) | **PASS** | Full WPF dashboard + ADB detection + native `UsbCamStudioEngine.dll` initialized with zero errors, **136.4 MB** working set RAM at idle |
| Android companion APK build (`assembleDebug`) | **PASS** | Built cleanly (`dist\android\UsbCamStudio.apk`, **0.80 MB**, API 26–34) |
| Real Android phone USB Camera2 → MediaCodec → ADB → MFT decode latency | **PASS (Xiaomi 2201116SI, Android 11)** | **720p30 ULL (3.6 Mbps):** **29.3–31.0 FPS**, **20.6–23.6 ms** pipeline latency, **18.3–19.8 ms** decode, **0 dropped frames**, `hw=1`. **1080p30 ULL (5.5 Mbps, cropped 1920×1088 → 1920×1080):** **26.6–27.2 FPS**, **56.5–62.0 ms** pipeline latency, **36.6–43.7 ms** decode, **8–13 drops/3 s** (Intel UHD GPU readback limit — 720p30 recommended for this laptop) |
| Streamlabs OBS GUI capture test | **NOT TESTED (Blocker)** | Streamlabs OBS is not installed on this machine |
| OBS Studio GUI capture test | **NOT TESTED (Blocker)** | OBS Studio is not installed on this machine |
| Windows 11 Media Foundation FrameServer Virtual Camera | **NOT IMPLEMENTED (Blocker)** | Requires EV/OV code-signing certificate & Windows 11 WDK/SDK (`mfvirtualcamera.h`); documented in `src/native/vcam/mf_vcam_notes.md` |
| Release code signing (`.exe` / `.dll` / installer) | **NOT SIGNED (Blocker)** | No OV/EV code-signing certificate available in this environment |
| Android APK signing | Debug keystore | Production release requires a private release keystore |
