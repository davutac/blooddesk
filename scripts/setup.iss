; Makes dist\BloodDesk-windows-setup.exe out of dist\BloodDesk.exe, with Inno Setup 6.
; "scripts/package-windows.ps1 -Release" runs it.
;
; It installs for one user, without an administrator, into a folder which that user may write to. That is
; what lets an installed BloodDesk update itself in place, the same way as the portable one.

#ifndef Version
  #error Run scripts/package-windows.ps1 -Release instead
#endif

[Setup]
AppId=app.blooddesk
AppName=BloodDesk
; Windows would go on showing the version that was installed first, so it gets to know none.
AppVerName=BloodDesk
AppPublisher=davutac
AppPublisherURL=https://github.com/davutac/blooddesk
VersionInfoVersion={#Version}
DefaultDirName={localappdata}\Programs\BloodDesk
PrivilegesRequired=lowest
DisableDirPage=yes
DisableProgramGroupPage=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
; One that is open gets closed first, and the last page starts the new one.
CloseApplications=yes
RestartApplications=no
SetupIconFile=..\assets\icon.ico
UninstallDisplayIcon={app}\BloodDesk.exe
WizardStyle=modern
Compression=lzma2/max
SolidCompression=yes
OutputDir=..\dist
OutputBaseFilename=BloodDesk-windows-setup

[Tasks]
Name: desktopicon; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "..\dist\BloodDesk.exe"; DestDir: "{app}"; Flags: ignoreversion
; The program has these in it too, for "BloodDesk.exe licenses".
Source: "..\LICENSE"; DestDir: "{app}"; DestName: "LICENSE.txt"; Flags: ignoreversion
Source: "..\THIRD-PARTY-NOTICES.txt"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\BloodDesk"; Filename: "{app}\BloodDesk.exe"
Name: "{autodesktop}\BloodDesk"; Filename: "{app}\BloodDesk.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\BloodDesk.exe"; Description: "{cm:LaunchProgram,BloodDesk}"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
; What an update may leave behind.
Type: files; Name: "{app}\BloodDesk.exe.old"
Type: files; Name: "{app}\BloodDesk.exe.new"

[Code]
function Installed: String;
begin
  Result := ExpandConstant('{app}\BloodDesk.exe');
end;

{ Nobody may write to a program that is running. }
function IsOpen: Boolean;
var
  F: TFileStream;
begin
  Result := False;
  if not FileExists(Installed) then
    Exit;
  try
    F := TFileStream.Create(Installed, fmOpenReadWrite or fmShareExclusive);
    F.Free;
  except
    Result := True;
  end;
end;

function HasMonitor: Boolean;
var
  Kinds, Devices: TArrayOfString;
  Kind, Id: String;
  I, J: Integer;
begin
  Result := False;
  if not RegGetSubkeyNames(HKLM, 'SYSTEM\CurrentControlSet\Enum\ROOT', Kinds) then
    Exit;
  for I := 0 to GetArrayLength(Kinds) - 1 do
  begin
    Kind := 'SYSTEM\CurrentControlSet\Enum\ROOT\' + Kinds[I];
    if RegGetSubkeyNames(HKLM, Kind, Devices) then
      for J := 0 to GetArrayLength(Devices) - 1 do
        if RegQueryMultiStringValue(HKLM, Kind + '\' + Devices[J], 'HardwareID', Id) then
          if Pos('root\blooddeskmonitor', Lowercase(Id)) = 1 then
            Result := True;
  end;
end;

{ "Share in the background", "Administrator prompts" and the virtual monitor live outside our folder. }
function HasExtras: Boolean;
begin
  Result := RegKeyExists(HKLM, 'SYSTEM\CurrentControlSet\Services\BloodDesk')
    or RegKeyExists(HKLM, 'SYSTEM\CurrentControlSet\Services\BloodDeskHelper')
    or HasMonitor;
end;

{ All of them in one go, so that Windows asks for an administrator only once. }
procedure DropExtras;
var
  Run: String;
  Code: Integer;
begin
  Run := 'start "" /wait "' + Installed + '" ';
  ShellExec('runas', ExpandConstant('{cmd}'),
    '/s /c "' + Run + 'service off & ' + Run + 'helper off & ' + Run + 'monitor off'
    + ' & netsh advfirewall firewall delete rule name=all program="' + Installed + '""',
    '', SW_HIDE, ewWaitUntilTerminated, Code);
end;

function InitializeUninstall: Boolean;
begin
  Result := False;
  while IsOpen do
    if SuppressibleMsgBox('BloodDesk is still open. Close it, then try again.', mbError, MB_RETRYCANCEL, IDCANCEL) <> IDRETRY then
      Exit;
  if HasExtras then
  begin
    DropExtras;
    if HasExtras then
      if SuppressibleMsgBox('Some parts of BloodDesk that need an administrator are still there, such as the one that shares this computer in the background. Without BloodDesk they are hard to remove.'
        + #13#10#13#10 + 'Uninstall it anyway?', mbConfirmation, MB_YESNO or MB_DEFBUTTON2, IDNO) <> IDYES then
        Exit;
  end;
  Result := True;
end;
