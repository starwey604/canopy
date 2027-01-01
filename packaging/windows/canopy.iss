#ifndef AppVersion
  #define AppVersion "0.1.0"
#endif
#ifndef SourceDir
  #define SourceDir "..\.."
#endif
#ifndef StageDir
  #define StageDir "..\..\build\package-stage"
#endif
#ifndef OutputDir
  #define OutputDir "..\..\dist"
#endif
#ifndef OutputBaseFilename
  #define OutputBaseFilename "Canopy-" + AppVersion + "-windows-x64-setup"
#endif

[Setup]
AppId={{8F5E7231-6D1A-4D5A-9B0C-4A2E8D3B7C91}
AppName=Canopy
AppVersion={#AppVersion}
AppVerName=Canopy {#AppVersion}
AppPublisher=WispCAN
AppPublisherURL=https://github.com/starwey604/canopy
AppSupportURL=https://github.com/starwey604/canopy/issues
AppUpdatesURL=https://github.com/starwey604/canopy/releases
DefaultDirName={autopf}\Canopy
DefaultGroupName=Canopy
AllowNoIcons=yes
LicenseFile={#SourceDir}\LICENSE
OutputDir={#OutputDir}
OutputBaseFilename={#OutputBaseFilename}
SetupIconFile={#SourceDir}\assets\icons\canopy.ico
UninstallDisplayIcon={app}\Canopy.exe
UninstallDisplayName=Canopy {#AppVersion}
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
DisableProgramGroupPage=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\Canopy"; Filename: "{app}\Canopy.exe"
Name: "{autodesktop}\Canopy"; Filename: "{app}\Canopy.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\Canopy.exe"; Description: "{cm:LaunchProgram,Canopy}"; Flags: nowait postinstall skipifsilent
