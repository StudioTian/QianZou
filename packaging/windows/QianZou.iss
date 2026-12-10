[Setup]
AppId={{907F895A-1937-4C59-BF3F-933BEC51FC6A}
LicenseFile={#Source}\LICENSE
AppName=QianZou
AppVersion={#Version}
AppVerName=QianZou {#Version}
AppPublisher=StudioTian
DefaultDirName={localappdata}\Programs\QianZou
DefaultGroupName=QianZou
PrivilegesRequired=lowest
ArchitecturesAllowed={#Arch}
ArchitecturesInstallIn64BitMode={#Arch}
WizardStyle=modern
SetupIconFile=..\..\resources\icon\QianZou.ico
UninstallDisplayIcon={app}\QianZou.exe
OutputDir={#Output}
OutputBaseFilename=QianZou-{#Version}-windows-{#Arch}-setup
Compression=lzma2
SolidCompression=yes

[Messages]
SetupWindowTitle=QianZou {#Version} Setup

[Files]
Source: "{#Source}\*"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\QianZou"; Filename: "{app}\QianZou.exe"
