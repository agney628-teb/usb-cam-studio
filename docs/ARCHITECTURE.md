# USB Cam Studio — Architecture & Design

## 1. End-to-End Pipeline

```text
┌───────────────────────── Android Smartphone (API 26+) ─────────────────────────┐
│ Camera2 API (TEMPLATE_RECORD / TEMPLATE_PREVIEW)                               │
│   └─► Hardware Surface (COLOR_FormatSurface) — ZERO CPU copy                   │
│         └─► MediaCodec H.264 HW Encoder                                        │
│               • KEY_LATENCY = 0 / KEY_PRIORITY = 0 (real-time)                 │
│               • B-frames disabled (KEY_MAX_B_FRAMES = 0, Baseline/Constrained) │
│               • Low-latency CBR/VBR bitrate tuned per performance mode         │
│               • Immediate SPS/PPS prepended to IDR frames                      │
│               └─► StreamServer (127.0.0.1:27189, TCP_NODELAY)                  │
└───────────────────────────────────────┬────────────────────────────────────────┘
                                        │  USB Cable (ADB forward tcp:27189)
                                        │  Binary Protocol v1 (24-byte header)
┌───────────────────────────────────────▼────────────────────────────────────────┐
│ Windows 10 / 11 x64 — UsbCamStudio.exe (.NET 8 WPF)                            │
│   ├── AdbManager (bundled platform-tools, auto-detect, auth state, reconnect)  │
│   ├── NativeUvcDetector (detects native USB UVC webcams & prefers UVC)         │
│   └── UsbCamStudioEngine.dll (C++ real-time video engine)                      │
│         ├── Network Thread: TCP_NODELAY reader → bounded H.264 packet slot     │
│         │     • Drops outdated non-keyframe deltas if decode falls behind      │
│         │     • Requests IDR keyframe on recovery                              │
│         ├── Decode Thread: Windows Media Foundation H.264 MFT Decoder          │
│         │     • Attempts DXVA / Direct3D 11 hardware acceleration first        │
│         │     • CODECAPI_AVLowLatencyMode = TRUE                               │
│         │     • Automatic software MFT fallback on unsupported GPUs            │
│         │     • Outputs tightly packed NV12                                    │
│         ├── Fast Post-Process (only when user requests non-default transform)  │
│         │     • Optional H-Flip / V-Flip / 0°/90°/180°/270° rotation           │
│         │     • Optional Y-plane brightness/contrast                           │
│         ├── Direct Preview Callback (BGRA32, skipped when Preview disabled)    │
│         └── Triple-Buffered Shared Memory IPC (Local\UsbCamStudio_FrameBuffer) │
└───────────────────────────────────────┬────────────────────────────────────────┘
                                        │  Zero-queue latest-frame shared memory
                                        │  + Win32 auto-reset event
┌───────────────────────────────────────▼────────────────────────────────────────┐
│ Streamlabs OBS / OBS Studio / Teams / Zoom / Meet / Windows Camera             │
│   └── UsbCamStudioVCam.dll (Pure-COM DirectShow Capture Source)                │
│         • Friendly name: "USB Cam Studio Virtual Camera"                       │
│         • Negotiates NV12 → YUY2 → RGB32 (BGRA32)                              │
│         • Supports 640×480, 1280×720, 1920×1080 @ 24 / 30 / 60 FPS             │
│         • Per-user (HKCU) or machine-wide (HKLM) registration                  │
│         • Standby status frame when phone is disconnected (never crashes host) │
└────────────────────────────────────────────────────────────────────────────────┘
```

## 2. Technology Evaluation

| Layer | Chosen | Why |
|---|---|---|
| Windows UI | C# .NET 8 WPF | Native Windows 11 styling, low RAM/CPU, fast async orchestration, built-in `WriteableBitmap` preview |
| Video Engine | C++ + Windows Media Foundation + D3D11 | Ships with Windows 10/11 (zero 100 MB FFmpeg redistribution needed), hardware DXVA/QuickSync/NVDEC/AMF H.264 decoding out of the box, automatic software fallback |
| Virtual Camera | Pure-COM DirectShow DLL (`UsbCamStudioVCam.dll`) | Universally supported by Streamlabs OBS, OBS Studio, Zoom, Teams, Chrome/Meet, and legacy apps; compiles cleanly with both MSVC and MinGW-w64; supports per-user registration without disabling Windows security |
| Win11 MF VCam | Documented architecture | See `src/native/vcam/mf_vcam_notes.md` — `MFCreateVirtualCamera` requires a **signed, trusted FrameServer COM MFT** (cannot bypass Windows driver/COM trust). DirectShow is reliable across Windows 10 & 11 today; a signed MF VCam wrapper can be added when an EV/OV code-signing certificate is available |
| Android App | Kotlin + Camera2 + MediaCodec | Zero-copy `Surface` input into hardware H.264 encoder, Android 8.0+ (API 26), minimal memory and battery overhead, visible foreground service |
| USB Transport | ADB `forward` + localhost TCP (`TCP_NODELAY`) | Offline, works on Samsung/Redmi/Realme/OnePlus/Pixel without custom kernel drivers, automatic reconnect via USB device polling |

## 3. Latency Budget (Target < 50 ms on capable hardware)

| Stage | Typical HW-Accelerated | Notes |
|---|---|---|
| Camera2 sensor exposure & readout | 10–16 ms (60 FPS) / 16–33 ms (30 FPS) | Bounded by shutter speed |
| MediaCodec HW H.264 encode | 4–10 ms | `KEY_LATENCY=0`, zero B-frames |
| ADB USB 2.0/3.0 transfer | 1–4 ms | `TCP_NODELAY`, raw Annex-B NALs |
| MF D3D11/DXVA HW decode | 3–8 ms | `CODECAPI_AVLowLatencyMode=TRUE` |
| Shared memory + VCam push | < 1–2 ms | Triple-buffered NV12, no queue |
| **Estimated total (60 FPS capable)** | **~20–40 ms** | Measured via PING/PONG clock sync + device capture timestamps |

## 4. Real Latency Measurement Design

USB Cam Studio never fabricates latency numbers:
1. Windows sends `PKT_PING` carrying `t1 = QPC_microseconds`.
2. Android immediately replies `PKT_PONG` echoing `t1` and attaching `tDev = SystemClock.elapsedRealtimeNanos() / 1000`.
3. Windows measures `rtt = t2 - t1` and updates a smoothed clock offset `offset = tDev - (t1 + rtt / 2)` (keeping minimum-RTT samples to eliminate USB jitter spikes).
4. Each `VIDEO_PACKET` carries the exact Camera2/MediaCodec presentation timestamp `frameTsUs` in the same `elapsedRealtime` domain.
5. On decode completion at `hostNowUs`, pipeline latency is computed as:
   `latencyMs = (hostNowUs + offset - frameTsUs) / 1000.0`

## 5. Threading & Memory Safety

- **Zero unbounded queues:** At most 1 latest decoded frame slot + triple-buffered shared memory IPC.
- **Torn-read protection:** Reader compares `slot.seq` before and after `memcpy`; retries once on concurrent overwrite.
- **Disconnect resilience:** Socket timeout / EOF transitions cleanly to `Disconnected`, stops decode thread, marks `writerActive = 0`, and keeps the DirectShow filter alive outputting a dark standby frame so Streamlabs OBS never hangs.
- **Offline security:** Binds strictly to `127.0.0.1:27189`, zero cloud traffic, zero telemetry, explicit Android camera permission and persistent foreground notification.
