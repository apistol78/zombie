; Inno Setup script for the Windows installer.
;
; The content is too large for NSIS, and the installer too large for a single GitHub release
; asset; both stop at 2 GB. It is therefore split into "Zombie Setup.exe" and
; "Zombie Setup-<n>.bin", which must be kept in the same folder when installing.

#define Name "Zombie"
#define Version "1.0.0"
#define Publisher "Anders Pistol"
#define Executable "bin64\Traktor.Runtime.App.exe"

[Setup]
AppId={#Name}
AppName={#Name}
AppVersion={#Version}
AppVerName={#Name} v{#Version}
AppPublisher={#Publisher}
AppCopyright=Copyright (C) 2026 {#Publisher}
VersionInfoVersion={#Version}
SourceDir=..
OutputDir=.
OutputBaseFilename={#Name} Setup
LicenseFile=LICENSE
DefaultDirName={autopf}\{#Name}
UninstallDisplayIcon={app}\{#Executable}
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
DisableWelcomePage=no
DisableDirPage=no
DisableProgramGroupPage=yes
Compression=lzma2/max
LZMAUseSeparateProcess=yes
LZMANumBlockThreads=4
DiskSpanning=yes
DiskSliceSize=2000000000

[Files]
Source: "output\Zombie\Windows\bin64\*"; DestDir: "{app}\bin64"; Flags: ignoreversion
Source: "output\Zombie\Windows\Application.config"; DestDir: "{app}"; Flags: ignoreversion
Source: "output\Zombie\Windows\Content.compact"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autodesktop}\{#Name}"; Filename: "{app}\{#Executable}"; WorkingDir: "{app}"

; Remove what the earlier NSIS installer registered; its uninstaller would delete this installation.
[InstallDelete]
Type: files; Name: "{app}\Uninstaller.exe"

[Registry]
Root: HKLM32; Subkey: "Software\Microsoft\Windows\CurrentVersion\Uninstall\{#Name}"; Flags: deletekey
