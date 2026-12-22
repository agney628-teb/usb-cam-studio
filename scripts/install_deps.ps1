# Installs required build dependencies in user space (no admin required)
$ErrorActionPreference = "Continue"

Write-Host "Installing .NET 8 SDK (user scope)..."
$dotnetDir = "$env:LOCALAPPDATA\Microsoft\dotnet"
if (-not (Test-Path "$dotnetDir\dotnet.exe")) {
    New-Item -ItemType Directory -Force -Path $dotnetDir | Out-Null
    $inst = "$env:TEMP\dotnet-install.ps1"
    Invoke-WebRequest -Uri "https://dot.net/v1/dotnet-install.ps1" -OutFile $inst -UseBasicParsing
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File $inst -Channel 8.0 -InstallDir $dotnetDir
}

Write-Host "Installing Inno Setup 6 (user scope)..."
winget install --id JRSoftware.InnoSetup --scope user --silent --accept-package-agreements --accept-source-agreements

Write-Host "Installing WinLibs MinGW-w64 UCRT (C++ compiler)..."
winget install --id BrechtSanders.WinLibs.POSIX.UCRT --silent --accept-package-agreements --accept-source-agreements

Write-Host "Dependency setup complete."
