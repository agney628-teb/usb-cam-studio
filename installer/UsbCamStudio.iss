; USB Cam Studio — Inno Setup 6 Installer Script
; Installs desktop app, native video engine, ADB platform-tools, Android companion APK,
; and cleanly registers/unregisters "USB Cam Studio Virtual Camera".

#define MyAppName      "USB Cam Studio"
#define MyAppVersion   "1.0.0"
#define MyAppPublisher "USB Cam Studio"
#define MyAppExeName   "UsbCamStudio.exe"

[Setup]
AppId={{8F2C6D4A-5B3E-4C19-9A7D-2E1B4C6F8A01}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher={#MyAppPublisher}
DefaultDirName={autopf}\{#MyAppName}
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
OutputDir=..\dist\installer
OutputBaseFilename=UsbCamStudio-Setup-{#MyAppVersion}
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
UninstallDisplayIcon={app}\{#MyAppExeName}

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "..\dist\app\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "..\docs\*"; DestDir: "{app}\docs"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "..\README.md"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Run]
; Register DirectShow Virtual Camera cleanly (per-user if unelevated, system-wide if elevated)
Filename: "regsvr32.exe"; Parameters: "/s /n /i:user ""{app}\UsbCamStudioVCam.dll"""; Flags: runhidden waituntilterminated; Check: not IsAdminInstallMode
Filename: "regsvr32.exe"; Parameters: "/s ""{app}\UsbCamStudioVCam.dll"""; Flags: runhidden waituntilterminated; Check: IsAdminInstallMode
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent

[UninstallRun]
Filename: "regsvr32.exe"; Parameters: "/s /u ""{app}\UsbCamStudioVCam.dll"""; Flags: runhidden waituntilterminated; RunOnceId: "UnregVCam"
