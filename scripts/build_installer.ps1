# Compiles the Inno Setup 6 Windows installer
$ErrorActionPreference = "Stop"

$Root = Resolve-Path "$PSScriptRoot\.."
$Iss = Join-Path $Root "installer\UsbCamStudio.iss"

$isccCmd = Get-Command ISCC.exe -ErrorAction SilentlyContinue
$Iscc = if ($isccCmd) { $isccCmd.Source } else { $null }
if (-not $Iscc) {
    $cands = @(
        "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe",
        "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
        "$env:ProgramFiles\Inno Setup 6\ISCC.exe"
    )
    foreach ($c in $cands) { if (Test-Path $c) { $Iscc = $c; break } }
}
if (-not $Iscc) { throw "Inno Setup 6 ISCC.exe not found. Run scripts\install_deps.ps1 first." }

Write-Host "Using Inno Setup: $Iscc"
& $Iscc $Iss
if ($LASTEXITCODE -ne 0) { throw "Inno Setup build failed!" }
Write-Host "Installer created in $Root\dist\installer"
