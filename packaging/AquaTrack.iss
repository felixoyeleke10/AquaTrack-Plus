; Inno Setup recipe; run by packaging\build_installer.ps1.
#ifndef Version
  #error Pass /DVersion=x.y.z
#endif

[Setup]
AppId={{7C0B1C0E-5B1D-4E0B-9B5E-2A5C7F6E3D41}
AppName=AquaTrack+
AppVersion={#Version}
AppPublisher=AquaTrack
; For this user only: no administrator needed, and the Python environment
; made beside the app stays writable.
PrivilegesRequired=lowest
DefaultDirName={localappdata}\Programs\AquaTrack
DefaultGroupName=AquaTrack+
DisableProgramGroupPage=yes
SourceDir=..
OutputDir=dist
OutputBaseFilename=AquaTrack-{#Version}-setup
Compression=lzma2
SolidCompression=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
UninstallDisplayIcon={app}\AquaTrack.exe
CloseApplications=yes

[Files]
Source: "dist\AquaTrack-{#Version}\*"; DestDir: "{app}"; Flags: recursesubdirs ignoreversion

[Icons]
Name: "{group}\AquaTrack+"; Filename: "{app}\AquaTrack.exe"
Name: "{group}\Finish AquaTrack+ setup"; Filename: "powershell.exe"; Parameters: "-ExecutionPolicy Bypass -File ""{app}\finish_setup.ps1"""

[Run]
Filename: "powershell.exe"; Parameters: "-ExecutionPolicy Bypass -File ""{app}\finish_setup.ps1"""; Description: "Get FFmpeg and the detector now (large download)"; Flags: postinstall skipifsilent
Filename: "{app}\AquaTrack.exe"; Description: "Start AquaTrack+"; Flags: postinstall nowait skipifsilent unchecked
