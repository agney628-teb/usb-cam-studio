# Registers or unregisters USB Cam Studio Virtual Camera (DirectShow COM filter)
param(
    [switch]$Unregister,
    [switch]$MachineWide
)

$ErrorActionPreference = "Stop"
$Root = Resolve-Path "$PSScriptRoot\.."
$Dll = Join-Path $Root "dist\app\UsbCamStudioVCam.dll"

if (-not (Test-Path $Dll)) { throw "Virtual camera DLL not found: $Dll" }

if ($Unregister) {
    $arg = if ($MachineWide) { "/s /u `"$Dll`"" } else { "/s /u /n /i:user `"$Dll`"" }
    $p = Start-Process regsvr32.exe -ArgumentList $arg -Wait -PassThru -NoNewWindow
    Write-Host "Unregistered (exit code $($p.ExitCode))"
} else {
    $arg = if ($MachineWide) { "/s `"$Dll`"" } else { "/s /n /i:user `"$Dll`"" }
    $p = Start-Process regsvr32.exe -ArgumentList $arg -Wait -PassThru -NoNewWindow
    if ($p.ExitCode -ne 0) { throw "regsvr32 failed with code $($p.ExitCode)" }
    Write-Host "Registered 'USB Cam Studio Virtual Camera' successfully ($(if ($MachineWide) {'HKLM'} else {'HKCU'}))."
}
