# Compiles C++ Native Video Engine, Pure-COM DirectShow Virtual Camera, and vcam_probe.exe
$ErrorActionPreference = "Stop"

$Root = Resolve-Path "$PSScriptRoot\.."
$NativeDir = Join-Path $Root "src\native"
$OutDir = Join-Path $Root "dist\app"
$BuildDir = Join-Path $Root "build\native"
New-Item -ItemType Directory -Force -Path $OutDir, $BuildDir | Out-Null

# Locate g++ (MinGW-w64 UCRT)
$gppCmd = Get-Command g++ -ErrorAction SilentlyContinue
$Gpp = if ($gppCmd) { $gppCmd.Source } else { $null }
if (-not $Gpp) {
    $pkgRoot = "$env:LOCALAPPDATA\Microsoft\WinGet\Packages"
    $found = Get-ChildItem $pkgRoot -Filter "g++.exe" -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($found) { $Gpp = $found.FullName }
}
if (-not $Gpp) {
    throw "MinGW-w64 g++.exe not found. Run scripts\install_deps.ps1 first."
}
$BinDir = Split-Path $Gpp -Parent
$env:PATH = "$BinDir;$env:PATH"
Write-Host "Using compiler: $Gpp"

Write-Host "[1/3] Building UsbCamStudioEngine.dll..."
& $Gpp -O3 -std=c++17 -shared -Wall -Wno-unknown-pragmas -DUNICODE -D_UNICODE `
    -I"$NativeDir\engine" -I"$NativeDir\common" -I"$Root\src\protocol" `
    "$NativeDir\engine\UsbCamEngine.cpp" "$NativeDir\engine\UsbCamEngine.def" `
    -o "$OutDir\UsbCamStudioEngine.dll" `
    -static -static-libgcc -static-libstdc++ `
    -lmfplat -lmfuuid -lmf -ld3d11 -ldxgi -lws2_32 -lole32 -loleaut32 -luuid
if ($LASTEXITCODE -ne 0) { throw "UsbCamStudioEngine.dll build failed!" }

Write-Host "[2/3] Building UsbCamStudioVCam.dll (DirectShow Virtual Camera)..."
& $Gpp -O3 -std=c++17 -shared -Wall -Wno-unknown-pragmas -DUNICODE -D_UNICODE `
    -I"$NativeDir\vcam" -I"$NativeDir\engine" -I"$NativeDir\common" `
    "$NativeDir\vcam\UsbCamStudioVCam.cpp" "$NativeDir\vcam\UsbCamStudioVCam.def" `
    -o "$OutDir\UsbCamStudioVCam.dll" `
    -static -static-libgcc -static-libstdc++ `
    -lstrmiids -lole32 -loleaut32 -luuid -ladvapi32 -lwinmm
if ($LASTEXITCODE -ne 0) { throw "UsbCamStudioVCam.dll build failed!" }

Write-Host "[3/3] Building vcam_probe.exe (DirectShow verification tool)..."
& $Gpp -O2 -std=c++17 -Wall -Wno-unknown-pragmas -DUNICODE -D_UNICODE `
    -I"$NativeDir\common" -I"$NativeDir\vcam" `
    "$Root\tests\vcam_probe\vcam_probe.cpp" `
    -o "$BuildDir\vcam_probe.exe" `
    -static -static-libgcc -static-libstdc++ `
    -lstrmiids -lole32 -loleaut32 -luuid
if ($LASTEXITCODE -ne 0) { throw "vcam_probe.exe build failed!" }

Write-Host "Native build complete!"
Get-Item "$OutDir\UsbCamStudioEngine.dll", "$OutDir\UsbCamStudioVCam.dll", "$BuildDir\vcam_probe.exe" |
    Select-Object Name, @{N='SizeKB';E={[math]::Round($_.Length/1KB,1)}} | Format-Table -AutoSize
