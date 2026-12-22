# Builds the Android companion APK using Gradle + JDK 17 + Android SDK
$ErrorActionPreference = "Stop"

$Root = Resolve-Path "$PSScriptRoot\.."
$AndroidDir = Join-Path $Root "src\android"
$OutDir = Join-Path $Root "dist\android"
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

if (-not $env:JAVA_HOME) {
    $javaCmd = Get-Command java -ErrorAction SilentlyContinue
    if ($javaCmd) {
        $env:JAVA_HOME = Split-Path (Split-Path $javaCmd.Source -Parent) -Parent
    }
}
if (-not $env:ANDROID_HOME) {
    $localSdk = "$env:LOCALAPPDATA\Android\Sdk"
    if (Test-Path $localSdk) {
        $env:ANDROID_HOME = $localSdk
        $env:ANDROID_SDK_ROOT = $localSdk
    }
}
if (-not $env:ANDROID_HOME) {
    throw "ANDROID_HOME is not set. Install Android SDK (API 34) and set ANDROID_HOME."
}

$gradleCmd = Get-Command gradle -ErrorAction SilentlyContinue
$Gradle = if ($gradleCmd) { $gradleCmd.Source } else { $null }
if (-not $Gradle) { throw "Gradle not found on PATH. Install Gradle 8.9+ or add it to PATH." }

Push-Location $AndroidDir
try {
    & $Gradle assembleDebug --no-daemon
    if ($LASTEXITCODE -ne 0) { throw "Android Gradle build failed!" }
} finally {
    Pop-Location
}

$BuiltApk = Join-Path $AndroidDir "app\build\outputs\apk\debug\app-debug.apk"
if (-not (Test-Path $BuiltApk)) { throw "Expected APK not found at $BuiltApk" }
Copy-Item $BuiltApk (Join-Path $OutDir "UsbCamStudio.apk") -Force
Write-Host "Android APK copied to: $OutDir\UsbCamStudio.apk"
