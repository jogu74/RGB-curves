#ifndef AppVersion
  #error Pass the Color Studio version with /DAppVersion
#endif

#ifdef TrialEdition
  #define EditionName "ColorStudio Trial for OBS"
  #define EditionSuffix "-Trial"
  #define Payload "..\build\trial-stage"
#else
  #define EditionName "ColorStudio for OBS"
  #define EditionSuffix ""
  #define Payload "..\dist"
#endif

[Setup]
AppId={{5420C30C-ABEC-4EE3-9653-28F04FAFC712}
AppName={#EditionName}
AppVersion={#AppVersion}
VersionInfoVersion={#AppVersion}
SetupIconFile=Color-Studio.ico
AppPublisher=Onkel J
AppPublisherURL=https://jogu74.itch.io/
AppSupportURL=https://jogu74.itch.io/
DefaultDirName={code:GetObsDirectory}
DefaultGroupName=Color Studio for OBS
DisableProgramGroupPage=yes
UsePreviousAppDir=no
DirExistsWarning=no
WizardStyle=modern
PrivilegesRequired=admin
ArchitecturesAllowed=x64os
ArchitecturesInstallIn64BitMode=x64os
CloseApplications=yes
CloseApplicationsFilter=obs-color-studio.dll,identity.effect
RestartApplications=no
UninstallFilesDir={app}\data\obs-plugins\obs-color-studio
UninstallDisplayIcon={uninstallexe}
OutputDir=..\dist
OutputBaseFilename=Color-Studio-{#AppVersion}{#EditionSuffix}-Windows-x64-Setup
Compression=lzma2
SolidCompression=yes

[Files]
Source: "{#Payload}\obs-plugins\64bit\obs-color-studio.dll"; DestDir: "{app}\obs-plugins\64bit"; Flags: ignoreversion
Source: "{#Payload}\data\obs-plugins\obs-color-studio\identity.effect"; DestDir: "{app}\data\obs-plugins\obs-color-studio"; Flags: ignoreversion
Source: "..\..\LICENSE"; DestDir: "{app}\data\obs-plugins\obs-color-studio"; DestName: "LICENSE.txt"; Flags: ignoreversion

#ifdef TrialEdition
Source: "trial-edition.txt"; DestDir: "{app}\data\obs-plugins\obs-color-studio"; Flags: ignoreversion
#else
[InstallDelete]
Type: files; Name: "{app}\data\obs-plugins\obs-color-studio\trial-edition.txt"
#endif

[Code]
function IsObsDirectory(const Directory: String): Boolean;
begin
  Result := FileExists(AddBackslash(Directory) + 'bin\64bit\obs64.exe') and
            FileExists(AddBackslash(Directory) + 'bin\64bit\obs.dll');
end;

function GetObsDirectory(Param: String): String;
var
  Directory: String;
begin
  if RegQueryStringValue(HKLM64, 'SOFTWARE\OBS Studio', '', Directory) and IsObsDirectory(Directory) then
    Result := Directory
  else if RegQueryStringValue(HKLM32, 'SOFTWARE\OBS Studio', '', Directory) and IsObsDirectory(Directory) then
    Result := Directory
  else
    Result := ExpandConstant('{autopf}\obs-studio');
end;

function ObsDirectoryError(): String;
begin
  Result := 'Choose the OBS Studio installation folder that contains bin\64bit\obs64.exe.';
end;

function NextButtonClick(PageId: Integer): Boolean;
begin
  Result := (PageId <> wpSelectDir) or IsObsDirectory(ExpandConstant('{app}'));
  if not Result then
    SuppressibleMsgBox(ObsDirectoryError(), mbError, MB_OK, IDOK);
end;

#ifdef TrialEdition
function HasFullEdition(): Boolean;
var
  Directory, DisplayName: String;
  Key: String;
begin
  if not FileExists(ExpandConstant('{app}\obs-plugins\64bit\obs-color-studio.dll')) then
  begin
    Result := False;
    exit;
  end;
  if not FileExists(ExpandConstant('{app}\data\obs-plugins\obs-color-studio\trial-edition.txt')) then
  begin
    Result := True;
    exit;
  end;
  Key := 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\{5420C30C-ABEC-4EE3-9653-28F04FAFC712}_is1';
  Result := RegQueryStringValue(HKLM64, Key, 'InstallLocation', Directory) and
            (CompareText(AddBackslash(Directory), AddBackslash(ExpandConstant('{app}'))) = 0) and
            RegQueryStringValue(HKLM64, Key, 'DisplayName', DisplayName) and
            (Pos('ColorStudio Trial', DisplayName) = 0);
end;
#endif

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';
  if not IsObsDirectory(ExpandConstant('{app}')) then
    Result := ObsDirectoryError();
#ifdef TrialEdition
  if (Result = '') and HasFullEdition() then
    Result := 'ColorStudio is already installed in this OBS directory. The trial will not replace the full version.';
#endif
end;
