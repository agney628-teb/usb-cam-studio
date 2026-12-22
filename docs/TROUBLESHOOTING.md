# USB Cam Studio — Troubleshooting Guide

## 1. Phone Not Detected ("No USB device")
- **Check the cable**: Many inexpensive cables only carry power. Use a confirmed **USB data cable**.
- **USB Mode**: Pull down Android notifications and switch USB mode from *Charging* to **File Transfer (MTP)**.
- **Enable USB Debugging**:
  - Samsung: Settings → About phone → Software information → tap *Build number* 7× → Settings → Developer options → **USB debugging**.
  - Xiaomi / Redmi / POCO: Settings → About phone → tap *MIUI / HyperOS version* 7× → Additional settings → Developer options → **USB debugging** (and **Install via USB** if installing APK).
  - Realme / OPPO / OnePlus: Settings → About device → Version → tap *Build number* 7× → Additional settings → Developer options → **USB debugging**.
- **Try another USB port**: Prefer rear motherboard USB 3.0 ports over unpowered front hubs.

## 2. "Auth pending" (Unauthorized)
- Unlock your phone screen.
- Tap **Allow** on the *Allow USB debugging?* dialog (check *Always allow from this computer*).
- If no dialog appears, open Developer options → **Revoke USB debugging authorizations**, then unplug and replug the cable.

## 3. "USB Cam Studio Virtual Camera" Missing in Streamlabs OBS / OBS Studio
- Click **Register VCam** in the USB Cam Studio top bar, then **completely restart** Streamlabs OBS / OBS Studio.
- Alternatively run:
  ```powershell
  .\scripts\register_vcam.ps1
  ```
- For machine-wide registration (all Windows user accounts), run an **elevated** PowerShell:
  ```powershell
  .\scripts\register_vcam.ps1 -MachineWide
  ```
- Verify DirectShow enumeration using the included probe tool:
  ```powershell
  .\build\native\vcam_probe.exe
  ```

## 4. Black or Standby Screen in Streamlabs OBS
- Confirm **Start Camera** is active in USB Cam Studio and live frames appear (or FPS > 0 in the **Monitor** tab).
- If the standby screen (`USB CAM STUDIO — CONNECT ANDROID VIA USB`) appears, the virtual camera is working properly and simply waiting for an active stream from the desktop app.
- In Streamlabs OBS, set **Video Format** to **NV12** (or **Any** / **YUY2**).

## 5. High Latency or Stuttering Frames
- Set Performance Mode to **Ultra Low Latency**.
- In Streamlabs OBS Video Capture Device properties, set **Buffering** to **Disable**.
- Lower resolution from `1080p` to `720p` on older laptops or USB 2.0 cables.
- Uncheck **Show Preview** in USB Cam Studio when OBS already previews the camera.
- Check the **Monitor** tab for **Phone Temp** — phones above 43 °C may thermally throttle hardware encoding.

## 6. Inspection Logs
Logs are stored strictly locally (never uploaded):
- Desktop UI log: `%LOCALAPPDATA%\USB Cam Studio\logs\desktop.log`
- Native engine & VCam log: `%LOCALAPPDATA%\USB Cam Studio\logs\native.log`
