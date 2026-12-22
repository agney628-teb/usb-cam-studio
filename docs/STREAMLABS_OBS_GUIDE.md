# Streamlabs OBS & OBS Studio Setup Guide

## Step-by-Step Setup

1. **Connect your Android phone** to your Windows 10/11 PC using a **USB data cable** (avoid charge-only cables).
2. On Android, open **Settings → About phone**, tap **Build number** 7 times to enable **Developer options**.
3. Open **Developer options → USB debugging** and toggle it **ON**.
4. Launch **USB Cam Studio** on Windows.
5. When prompted on your phone, check **Always allow from this computer** and tap **Allow**.
6. If the Android companion app is not yet installed, click **Install Android App (APK)** inside USB Cam Studio and approve the installation.
7. Click **Start Camera** in USB Cam Studio. Confirm live video appears in the preview window.
8. Open **Streamlabs OBS** (or **OBS Studio**).
9. Under **Sources**, click **+** → select **Video Capture Device** → **Add Source**.
10. Set **Device** to **`USB Cam Studio Virtual Camera`**.
11. Recommended capture settings:
    - **Resolution/FPS Type**: Custom
    - **Resolution**: `1280x720` or `1920x1080`
    - **FPS**: `30` or `60` (matching USB Cam Studio)
    - **Video Format**: `NV12` (preferred — lowest CPU overhead) or `YUY2`
    - **Buffering**: **Disable** (critical for ultra-low latency!)
12. Click **Done**. You can now minimize USB Cam Studio to the system tray or uncheck **Show Preview** to save CPU/RAM — **the virtual camera stays live**.

## Native USB UVC Mode (Android 14+ Phones)

If your smartphone natively supports **USB Webcam (UVC)** mode (select **Webcam** in the Android USB preferences notification):
- USB Cam Studio automatically detects the UVC camera and displays a green notification banner.
- Select the native UVC camera directly in Streamlabs OBS to bypass ADB streaming completely for even lower overhead.

## Tips for Best Quality & Lowest Latency

- Use **Ultra Low Latency** mode for live gaming/streaming.
- Disable **Show Preview** inside USB Cam Studio while streaming in Streamlabs OBS.
- Mount the phone on a stable tripod and lock **Manual Focus** + **Exposure** if lighting shifts frequently.
- Prefer a rear camera for noticeably sharper sensor optics and cleaner low-light performance.
