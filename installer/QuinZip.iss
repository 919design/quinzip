; Built by package.ps1. Installs for the current user only, so no administrator prompt.
#ifndef AppVersion
  #define AppVersion "1.0.1"
#endif

[Setup]
AppId={{6F0B7C2E-5B7A-4E43-9F2C-51A1D0C7B8A4}
AppName=QuinZip
AppVersion={#AppVersion}
AppPublisher=919DESIGN
AppPublisherURL=https://github.com/919design/quinzip
DefaultDirName={localappdata}\Programs\QuinZip
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.19041
DisableProgramGroupPage=yes
UninstallDisplayIcon={app}\QuinZip.exe
SetupIconFile=..\CPP\7zip\UI\FileManager\QuinZip.ico
OutputDir=..\build\release
OutputBaseFilename=QuinZip-{#AppVersion}-x64-setup
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern

[Tasks]
Name: associate; Description: "Offer QuinZip as an app for archive files"
Name: explorer; Description: "Add QuinZip to the File Explorer right-click menu"
Name: desktopicon; Description: "Create a desktop shortcut"; Flags: unchecked

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: recursesubdirs createallsubdirs ignoreversion

[Icons]
Name: "{autoprograms}\QuinZip"; Filename: "{app}\QuinZip.exe"
Name: "{autodesktop}\QuinZip"; Filename: "{app}\QuinZip.exe"; Tasks: desktopicon

[Run]
Filename: "{sys}\WindowsPowerShell\v1.0\powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -File ""{app}\register-associations.ps1"" -AppDirectory ""{app}"""; Flags: runhidden; Tasks: associate; StatusMsg: "Registering archive types..."
Filename: "{sys}\WindowsPowerShell\v1.0\powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -File ""{app}\register-explorer.ps1"" -AppDirectory ""{app}"""; Flags: runhidden; Tasks: explorer; StatusMsg: "Adding Explorer commands..."
Filename: "{app}\QuinZip.exe"; Description: "Open QuinZip"; Flags: postinstall nowait skipifsilent

[UninstallRun]
Filename: "{sys}\WindowsPowerShell\v1.0\powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -File ""{app}\register-associations.ps1"" -Remove"; Flags: runhidden; Tasks: associate; RunOnceId: "Associations"
Filename: "{sys}\WindowsPowerShell\v1.0\powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -File ""{app}\register-explorer.ps1"" -Remove"; Flags: runhidden; Tasks: explorer; RunOnceId: "Explorer"

#include "obsolete.iss"
