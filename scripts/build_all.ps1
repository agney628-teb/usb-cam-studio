# Automated end-to-end build script for USB Cam Studio
$ErrorActionPreference = "Stop"
$Scripts = $PSScriptRoot

Write-Host "=== Step 1: Android Companion APK ==="
& "$Scripts\build_android.ps1"

Write-Host "=== Step 2: Native C++ Video Engine & DirectShow Virtual Camera ==="
& "$Scripts\build_native.ps1"

Write-Host "=== Step 3: Windows .NET 8 WPF Desktop Application ==="
& "$Scripts\build_windows.ps1"

Write-Host "=== Step 4: Inno Setup Windows Installer ==="
& "$Scripts\build_installer.ps1"

Write-Host "=== ALL BUILDS COMPLETED SUCCESSFULLY ==="
