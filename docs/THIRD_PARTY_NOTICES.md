# Third-Party Notices & Licenses

USB Cam Studio itself is completely free of advertisements, subscriptions, telemetry, and watermarks. The packaged software and build toolchain interact with or include the following third-party components:

| Component | License | Usage |
|---|---|---|
| **Android SDK Platform-Tools (`adb.exe`, `AdbWinApi.dll`, `AdbWinUsbApi.dll`)** | Apache License 2.0 / Android SDK Terms | Bundled in `platform-tools\` for offline USB ADB transport. Full official notice is included in `platform-tools\NOTICE.txt`. |
| **.NET 8 Runtime & WPF** | MIT License | Self-contained Windows x64 runtime bundled with `UsbCamStudio.exe`. |
| **MinGW-w64 / WinLibs GCC Runtime** | GPLv3 with GCC Runtime Library Exception / Public Domain (MinGW-w64 headers) | Statically linked C++/pthread runtime inside native DLLs. |
| **Kotlin Standard Library** | Apache License 2.0 | Packaged inside the Android companion APK. |
| **Inno Setup 6** | Inno Setup License | Used to build the Windows setup installer executable. |
| **Windows Media Foundation / DirectShow / Direct3D 11** | Microsoft Windows OS Components | Dynamically linked system APIs provided by Windows 10/11 (not redistributed). |

All copyrights remain with their respective owners.
