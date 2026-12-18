; Inno Setup script. Build: ISCC /DAppVersion=1.13.0.0 /DRepoDir=<repo root> /DOutDir=<output dir> installer\setup.iss
; The package in <repo>\build\pkg must already be built and signed (scripts\build.cmd).
#ifndef AppVersion
  #define AppVersion "0.0.0.0"
#endif
#ifndef RepoDir
  #define RepoDir "."
#endif
#ifndef OutDir
  #define OutDir "."
#endif

[Setup]
AppId={{E3B8C1A4-6F2D-4B7A-9C35-1D4E8A7F2B60}
AppName=Studio Display XDR Camera Driver
AppVersion={#AppVersion}
AppPublisher=OpenBootProject
AppPublisherURL=https://github.com/OpenBootProject
DefaultDirName={commonpf}\OpenBoot\StudioDisplayXdrCamera
DisableProgramGroupPage=yes
DisableDirPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
WizardStyle=modern
LicenseFile={#RepoDir}\LICENSE
InfoBeforeFile={#RepoDir}\installer\info.txt
OutputDir={#OutDir}
OutputBaseFilename=StudioDisplayXdrCamera-Setup-{#AppVersion}
Compression=lzma2/max
SolidCompression=yes
UninstallDisplayName=Studio Display XDR Camera Driver
CloseApplications=no

[Files]
Source: "{#RepoDir}\build\pkg\*"; DestDir: "{app}\pkg"; Flags: ignoreversion recursesubdirs
Source: "{#RepoDir}\scripts\install.ps1"; DestDir: "{app}\scripts"; Flags: ignoreversion
Source: "{#RepoDir}\scripts\uninstall.ps1"; DestDir: "{app}\scripts"; Flags: ignoreversion
Source: "{#RepoDir}\LICENSE"; DestDir: "{app}"; Flags: ignoreversion

[Code]
function RunPs(const Args: String): Integer;
var Rc: Integer;
begin
  if not Exec(ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'),
              '-NoProfile -ExecutionPolicy Bypass ' + Args, '', SW_HIDE, ewWaitUntilTerminated, Rc) then Rc := -1;
  Result := Rc;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var Rc: Integer;
begin
  if CurStep = ssPostInstall then
  begin
    WizardForm.StatusLabel.Caption := 'Installing the camera driver (this takes about half a minute)...';
    Rc := RunPs('-File "' + ExpandConstant('{app}\scripts\install.ps1') + '" -Package "' + ExpandConstant('{app}\pkg') +
                '" -Cert "' + ExpandConstant('{app}\pkg\openboot-driver-signing.cer') + '" -Quiet');
    if Rc <> 0 then
      MsgBox('The driver installation failed (code ' + IntToStr(Rc) + '). See C:\ProgramData\XdrCam\install.log', mbError, MB_OK);
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usUninstall then
    RunPs('-File "' + ExpandConstant('{app}\scripts\uninstall.ps1') + '"');
end;
