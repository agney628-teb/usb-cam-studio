# Publishes .NET 8 WPF desktop app (win-x64) and bundles ADB platform-tools & Android APK
$ErrorActionPreference = "Stop"

$Root = Resolve-Path "$PSScriptRoot\.."
$Proj = Join-Path $Root "src\windows\UsbCamStudio.App\UsbCamStudio.App.csproj"
$OutDir = Join-Path $Root "dist\app"
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

# Locate dotnet
$dotnetCmd = Get-Command dotnet -ErrorAction SilentlyContinue
$Dotnet = if ($dotnetCmd) { $dotnetCmd.Source } else { $null }
if (-not $Dotnet) {
    $cand = "$env:LOCALAPPDATA\Microsoft\dotnet\dotnet.exe"
    if (Test-Path $cand) { $Dotnet = $cand }
}
if (-not $Dotnet) { throw ".NET 8 SDK not found. Run scripts\install_deps.ps1 first." }
Write-Host "Using dotnet: $Dotnet"

# Publish self-contained win-x64 so it runs on any Windows 10/11 PC without needing .NET preinstalled!
Write-Host "Publishing UsbCamStudio.exe (win-x64, self-contained)..."
& $Dotnet publish $Proj -c Release -r win-x64 --self-contained true `
    -p:PublishSingleFile=false -p:IncludeNativeLibrariesForSelfExtract=false `
    -o $OutDir
if ($LASTEXITCODE -ne 0) { throw "dotnet publish failed!" }

# Bundle official ADB platform-tools if available
$SdkPt = if ($env:ANDROID_HOME) { Join-Path $env:ANDROID_HOME "platform-tools" } else { "$env:LOCALAPPDATA\Android\Sdk\platform-tools" }
if (-not (Test-Path "$SdkPt\adb.exe")) {
    $SdkPt = "$env:LOCALAPPDATA\Android\Sdk\platform-tools"
}
if (Test-Path "$SdkPt\adb.exe") {
    $DstPt = Join-Path $OutDir "platform-tools"
    New-Item -ItemType Directory -Force -Path $DstPt | Out-Null
    foreach ($f in @("adb.exe", "AdbWinApi.dll", "AdbWinUsbApi.dll", "NOTICE.txt")) {
        $src = Join-Path $SdkPt $f
        if (Test-Path $src) { Copy-Item $src $DstPt -Force }
    }
    Write-Host "Bundled ADB platform-tools into $DstPt"
} else {
    Write-Warning "ADB platform-tools not found; copy adb.exe, AdbWinApi.dll, AdbWinUsbApi.dll to dist\app\platform-tools manually."
}

# Bundle built Android companion APK into app folder for explicit user-approved install
$ApkSrc = Join-Path $Root "dist\android\UsbCamStudio.apk"
if (Test-Path $ApkSrc) {
    $DstAndroid = Join-Path $OutDir "android"
    New-Item -ItemType Directory -Force -Path $DstAndroid | Out-Null
    Copy-Item $ApkSrc (Join-Path $DstAndroid "UsbCamStudio.apk") -Force
    Write-Host "Bundled companion APK into $DstAndroid"
}

Write-Host "Windows desktop app build complete: $OutDir\UsbCamStudio.exe"
