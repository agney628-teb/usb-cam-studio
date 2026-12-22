# Windows 11 Media Foundation Virtual Camera Investigation

## Overview
Windows 11 (22000+) introduced `MFCreateVirtualCamera` (exposed in `mfvirtualcamera.h`), allowing software cameras to register through Windows Camera Frame Server so they appear natively in modern UWP/Store apps (including the Windows 11 Camera app and Chromium apps using Media Foundation capture).

## Requirements & Constraints on Windows 11
1. **COM Activation & Code Signing**:
   - The `MFCreateVirtualCamera` API loads the virtual camera's `IMFMediaSource` COM class inside the elevated **`FrameServer`** system service (`svchost.exe`).
   - Microsoft enforces strict security requirements: the COM server DLL must be placed in a trusted system directory (e.g., `System32` or `Program Files`), registered in `HKLM`, and **properly code-signed** so Windows security policies and Smart App Control permit loading inside FrameServer.
2. **No Bypass Policy**:
   - Per security best practices, USB Cam Studio **must not** disable driver signature enforcement, weaken FrameServer security, or install unsigned kernel drivers.
3. **DirectShow Compatibility Today**:
   - Streamlabs OBS, OBS Studio, Zoom, Microsoft Teams, Discord, and Google Chrome (Google Meet) all natively support **DirectShow Video Capture Devices** (`CLSID_VideoInputDeviceCategory`).
   - `UsbCamStudioVCam.dll` implements a pure-COM DirectShow capture filter exposing `NV12`, `YUY2`, and `RGB32` with `IKsPropertySet(PIN_CATEGORY_CAPTURE)` and `IAMStreamConfig`, giving full cross-version compatibility on both **Windows 10** and **Windows 11** without requiring unsigned kernel drivers.

## Roadmap for Signed MF Virtual Camera Companion
When an OV/EV code-signing certificate is provisioned:
1. Wrap `SharedFrameReader` inside an `IMFMediaSource` / `IMFMediaStream` COM server DLL.
2. Sign the DLL with SignTool (`/fd sha256 /tr ...`).
3. Register in `HKLM` during elevated Inno Setup installation and call `MFCreateVirtualCamera(MFVirtualCameraType_SoftwareCameraSource, MFVirtualCameraLifetime_System, MFVirtualCameraAccess_AllUsers, L"USB Cam Studio Virtual Camera", clsidStr, ...)`.
4. Note: In this build environment, no code-signing certificate or MSVC Windows 11 SDK (`mfvirtualcamera.h`) is installed, so the **DirectShow Virtual Camera** is built, registered, and verified as the primary production virtual webcam.
