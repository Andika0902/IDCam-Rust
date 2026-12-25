; IDCam-Setup.exe - Inno Setup 6.5+ (x64, Windows 10/11)
; Dibangun lewat scripts\build-installer.ps1, yang menyiapkan StagingDir dengan struktur persis seperti folder instalasi.
; Semua path runtime mengikuti {app} (pilihan pengguna; drive apa pun). Tidak ada perubahan PATH global.

#ifndef MyAppVersion
  #define MyAppVersion "0.2.0"
#endif
#ifndef StagingDir
  #define StagingDir "..\artifacts\installer\staging"
#endif
#ifndef SourceRoot
  #define SourceRoot ".."
#endif

#define MyAppName "IDCam"
#define MyAppExe "IDCam.exe"
#define BrokerService "IDCamSharedMemoryBroker"

[Setup]
; AppId milik installer (bukan CLSID kamera). Jangan diubah: menjadi identitas upgrade/uninstall.
AppId={{0A120C5F-66B2-4A27-B74D-72012C6030E7}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher=IDCam
VersionInfoVersion={#MyAppVersion}
DefaultDirName={autopf}\IDCam
UsePreviousAppDir=yes
DefaultGroupName=IDCam
DisableProgramGroupPage=yes
AllowRootDirectory=no
DirExistsWarning=auto
DisableDirPage=no
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
OutputBaseFilename=IDCam-Setup
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
SetupIconFile={#SourceRoot}\assets\IDCam.ico
UninstallDisplayIcon={app}\{#MyAppExe}
UninstallDisplayName={#MyAppName}
CloseApplications=yes
CloseApplicationsFilter={#MyAppExe},adb.exe
RestartApplications=no
ChangesEnvironment=no
; Nama folder registry installer: HKLM\Software\IDCam\InstallDir (lihat [Registry]); dibaca aplikasi untuk mengenali instalasi terkelola.

[Languages]
Name: "indonesian"; MessagesFile: "Languages\Indonesian.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[CustomMessages]
indonesian.DesktopIcon=Buat pintasan IDCam di Desktop
indonesian.LaunchIDCam=Jalankan IDCam sekarang
indonesian.UpdateAction=Update
indonesian.InstallingComponents=Memasang layanan broker dan kamera virtual IDCam...
indonesian.ErrBadDir=Folder instalasi tidak valid.%n%nPilih folder khusus di drive lokal (mis. D:\IDCam). Folder profil pengguna, jaringan (UNC), dan akar drive tidak diperbolehkan karena komponen sistem IDCam dimuat oleh layanan Windows.
indonesian.ErrNoPowerShell=Windows PowerShell tidak ditemukan. Komponen sistem IDCam memerlukan Windows PowerShell 5.1.
indonesian.ErrComponents=Pemasangan komponen sistem IDCam gagal. Perubahan dibatalkan.%n%nRincian: %1%n%nLog: %2
indonesian.WarnMediaFoundation=IDCam terpasang, tetapi kamera virtual Media Foundation gagal didaftarkan. DirectShow dan broker tetap aktif (cukup untuk OBS, TikTok Live Studio, dll.).%n%nLihat log: %1
indonesian.ServiceStopFailed=Layanan IDCam Shared Memory Broker tidak dapat dihentikan. Tutup aplikasi yang memakai kamera IDCam lalu coba lagi.
indonesian.AdbStopFailed=ADB milik IDCam tidak dapat dihentikan. Tutup IDCam dan coba lagi.
indonesian.UninstallRunning=IDCam sedang berjalan. Klik Ya untuk menutupnya sekarang dan melanjutkan, atau Tidak untuk membatalkan.
indonesian.UninstallComponentsFailed=Komponen sistem IDCam belum berhasil dilepas sepenuhnya. Untuk melindungi Windows, proses uninstall dibatalkan dan file program dipertahankan.%n%nPerbaiki masalah lalu jalankan uninstall kembali. Rincian log: %1
indonesian.UninstallKeepData=Hapus juga pengaturan, log, dan data pribadi IDCam milik akun ini?%n%n(%1)%n%nPilih Tidak untuk mempertahankannya (disarankan bila Anda berencana memasang ulang).
english.DesktopIcon=Create an IDCam shortcut on the Desktop
english.LaunchIDCam=Launch IDCam now
english.UpdateAction=Update
english.InstallingComponents=Installing the IDCam broker service and virtual camera...
english.ErrBadDir=Invalid installation folder.%n%nChoose a dedicated folder on a local drive (e.g. D:\IDCam). User-profile folders, network (UNC) paths and drive roots are not allowed because IDCam system components are loaded by Windows services.
english.ErrNoPowerShell=Windows PowerShell was not found. IDCam system components require Windows PowerShell 5.1.
english.ErrComponents=Installing the IDCam system components failed. Changes were rolled back.%n%nDetails: %1%n%nLog: %2
english.WarnMediaFoundation=IDCam was installed, but the Media Foundation virtual camera could not be registered. DirectShow and the broker remain active (enough for OBS, TikTok Live Studio, etc.).%n%nSee log: %1
english.ServiceStopFailed=The IDCam Shared Memory Broker service could not be stopped. Close applications that use the IDCam camera and try again.
english.AdbStopFailed=IDCam's ADB could not be stopped. Close IDCam and try again.
english.UninstallRunning=IDCam is running. Click Yes to close it now and continue, or No to cancel.
english.UninstallComponentsFailed=Some IDCam system components could not be fully removed. To protect Windows, uninstall is cancelled and program files are retained.%n%nFix the issue and run uninstall again. Log details: %1
english.UninstallKeepData=Also delete IDCam settings, logs and personal data for this account?%n%n(%1)%n%nChoose No to keep them (recommended if you plan to reinstall).

[Tasks]
Name: "desktopicon"; Description: "{cm:DesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Dirs]
Name: "{app}\logs"

[Files]
Source: "{#SourceRoot}\installer\Stop-IDCamAdb.ps1"; Flags: dontcopy
; vcam: DLL dapat sedang dimuat aplikasi lain/Frame Server -> restartreplace.
Source: "{#StagingDir}\vcam\*"; DestDir: "{app}\vcam"; Flags: ignoreversion recursesubdirs createallsubdirs restartreplace uninsrestartdelete
Source: "{#StagingDir}\*"; DestDir: "{app}"; Excludes: "vcam\*,logs\*"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\IDCam"; Filename: "{app}\{#MyAppExe}"; WorkingDir: "{app}"
Name: "{group}\Uninstall IDCam"; Filename: "{uninstallexe}"
Name: "{autodesktop}\IDCam"; Filename: "{app}\{#MyAppExe}"; WorkingDir: "{app}"; Tasks: desktopicon

[Registry]
; Hanya administrator yang dapat menulis HKLM. VirtualCameraDriver memakai nilai ini untuk mengenali instalasi terkelola di lokasi mana pun.
Root: HKLM; Subkey: "SOFTWARE\IDCam"; ValueType: string; ValueName: "InstallDir"; ValueData: "{app}"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\IDCam"; ValueType: string; ValueName: "Version"; ValueData: "{#MyAppVersion}"; Flags: uninsdeletevalue

[Run]
Filename: "{app}\{#MyAppExe}"; Description: "{cm:LaunchIDCam}"; WorkingDir: "{app}"; Flags: nowait postinstall skipifsilent runasoriginaluser

[UninstallDelete]
Type: filesandordirs; Name: "{app}\logs"

[Code]
var
  MediaFoundationWarning: Boolean;
  ComponentLogHint: String;
  ExistingInstallation: Boolean;
  ExistingInstallDir: String;

function PowerShellExe: String;
begin
  Result := ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe');
end;

function RunPowerShellScript(const Script, Args: String; var ExitCode: Integer): Boolean;
begin
  Result := Exec(PowerShellExe,
    '-NoProfile -NonInteractive -ExecutionPolicy Bypass -File "' + Script + '" ' + Args,
    '', SW_HIDE, ewWaitUntilTerminated, ExitCode);
end;

function ServiceExists: Boolean;
var Code: Integer;
begin
  Result := Exec(ExpandConstant('{sys}\sc.exe'), 'query {#BrokerService}', '', SW_HIDE, ewWaitUntilTerminated, Code) and (Code = 0);
end;

function ServiceStopped: Boolean;
var Code: Integer;
begin
  { sc query mengembalikan 1060 bila service tidak ada; selain itu cari status STOPPED. }
  Result := (not ServiceExists) or
    (Exec(ExpandConstant('{cmd}'), '/c sc query {#BrokerService} | findstr /C:"STOPPED"', '', SW_HIDE, ewWaitUntilTerminated, Code) and (Code = 0));
end;

function StopBrokerService: Boolean;
var Code, I: Integer;
begin
  Result := True;
  if not ServiceExists then Exit;
  Exec(ExpandConstant('{sys}\sc.exe'), 'stop {#BrokerService}', '', SW_HIDE, ewWaitUntilTerminated, Code);
  for I := 1 to 40 do
  begin
    if ServiceStopped then Exit;
    Sleep(500);
  end;
  Result := ServiceStopped;
end;

function IsIDCamRunning: Boolean;
var Code: Integer;
begin
  Result := Exec(ExpandConstant('{cmd}'), '/c tasklist /FI "IMAGENAME eq {#MyAppExe}" /NH | findstr /I /C:"{#MyAppExe}"', '', SW_HIDE, ewWaitUntilTerminated, Code) and (Code = 0);
end;

function InitializeSetup: Boolean;
var InstallDir: String;
begin
  Result := True;
  ExistingInstallation := False;
  ExistingInstallDir := '';
  if not FileExists(PowerShellExe) then
  begin
    MsgBox(CustomMessage('ErrNoPowerShell'), mbCriticalError, MB_OK);
    Result := False;
  end;
  { Use only the installer-owned location when the registered executable exists. }
  if RegQueryStringValue(HKLM64, 'SOFTWARE\IDCam', 'InstallDir', InstallDir) or
     RegQueryStringValue(HKLM, 'SOFTWARE\IDCam', 'InstallDir', InstallDir) then
  begin
    if FileExists(AddBackslash(InstallDir) + '{#MyAppExe}') then
    begin
      ExistingInstallation := True;
      ExistingInstallDir := RemoveBackslashUnlessRoot(InstallDir);
    end;
  end;
end;

procedure InitializeWizard;
begin
  if ExistingInstallation then
    WizardForm.DirEdit.Text := ExistingInstallDir;
end;

function ShouldSkipPage(PageID: Integer): Boolean;
begin
  Result := ExistingInstallation and (PageID = wpSelectDir);
end;

function IsBadInstallDir(const Dir: String): Boolean;
var Full, Profile, SysDrive: String;
begin
  Full := AddBackslash(ExpandFileName(Dir));
  Result := False;
  if (Length(Full) < 4) or (Copy(Full, 1, 2) = '\') then begin Result := True; Exit; end;
  { akar drive "D:\" }
  if (Length(Full) = 3) and (Full[2] = ':') then begin Result := True; Exit; end;
  Profile := AddBackslash(ExpandConstant('{%USERPROFILE|C:\Users\Default}'));
  SysDrive := AddBackslash(ExpandConstant('{sd}')) + 'Users\';
  if (CompareText(Copy(Full, 1, Length(Profile)), Profile) = 0) or
     (CompareText(Copy(Full, 1, Length(SysDrive)), SysDrive) = 0) then Result := True;
end;

function NextButtonClick(CurPageID: Integer): Boolean;
begin
  Result := True;
  if CurPageID = wpSelectDir then
    if IsBadInstallDir(WizardDirValue) then
    begin
      MsgBox(CustomMessage('ErrBadDir'), mbError, MB_OK);
      Result := False;
    end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var Code: Integer;
begin
  Result := '';
  { Hentikan hanya adb.exe dari folder instalasi ini sebelum berkas diganti. }
  ExtractTemporaryFile('Stop-IDCamAdb.ps1');
  Code := -1;
  if (not RunPowerShellScript(ExpandConstant('{tmp}\Stop-IDCamAdb.ps1'),
    '-InstallDirectory "' + WizardDirValue + '"', Code)) or (Code <> 0) then
  begin
    Result := CustomMessage('AdbStopFailed');
    Exit;
  end;
  { Upgrade: lepas file broker yang terkunci. IDCam.exe ditutup oleh CloseApplications. }
  if not StopBrokerService then
    Result := CustomMessage('ServiceStopFailed');
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  LogDir: String;
  InstallCode, CleanupCode: Integer;
  Started: Boolean;
begin
  if CurStep = ssPostInstall then
  begin
    WizardForm.StatusLabel.Caption := CustomMessage('InstallingComponents');
    WizardForm.FilenameLabel.Caption := ExpandConstant('{app}');
    LogDir := ExpandConstant('{app}\logs');
    ComponentLogHint := LogDir;
    InstallCode := -1;
    Started := RunPowerShellScript(ExpandConstant('{app}\installer\Install-IDCamComponents.ps1'),
      '-InstallDirectory "' + ExpandConstant('{app}') + '"', InstallCode);
    if (not Started) or ((InstallCode <> 0) and (InstallCode <> 10)) then
    begin
      { Batalkan registrasi parsial supaya tidak ada service/kamera yatim, lalu hentikan setup. }
      RunPowerShellScript(ExpandConstant('{app}\installer\Uninstall-IDCamComponents.ps1'),
        '-InstallDirectory "' + ExpandConstant('{app}') + '"', CleanupCode);
      RaiseException(FmtMessage(CustomMessage('ErrComponents'), [IntToStr(InstallCode), LogDir]));
    end;
    MediaFoundationWarning := (InstallCode = 10);

    { Teruskan pilihan bahasa wizard ke profil pengguna yang benar-benar menjalankan IDCam.
      Marker dikonsumsi sekali oleh JsonSettingsService saat startup, lalu disimpan ke settings.json. }
    if not ForceDirectories(ExpandConstant('{localappdata}\IDCam')) then
      RaiseException('Could not create the IDCam user settings directory.');
    if not SaveStringToFile(ExpandConstant('{localappdata}\IDCam\installer-language.txt'), ActiveLanguage, False) then
      RaiseException('Could not save the selected IDCam application language.');
  end;
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  if (CurPageID = wpReady) and ExistingInstallation then
    WizardForm.NextButton.Caption := CustomMessage('UpdateAction');
  if (CurPageID = wpFinished) and MediaFoundationWarning then
    MsgBox(FmtMessage(CustomMessage('WarnMediaFoundation'), [ComponentLogHint]), mbInformation, MB_OK);
end;

{ ---------- Uninstall ---------- }

function InitializeUninstall: Boolean;
var Code: Integer; Started: Boolean;
begin
  Result := True;
  if IsIDCamRunning then
  begin
    if UninstallSilent or (MsgBox(CustomMessage('UninstallRunning'), mbConfirmation, MB_YESNO) = IDYES) then
    begin
      Exec(ExpandConstant('{sys}\taskkill.exe'), '/IM {#MyAppExe} /T', '', SW_HIDE, ewWaitUntilTerminated, Code);
      Sleep(2000);
      if IsIDCamRunning then
        Exec(ExpandConstant('{sys}\taskkill.exe'), '/F /IM {#MyAppExe} /T', '', SW_HIDE, ewWaitUntilTerminated, Code);
      Sleep(500);
      Result := not IsIDCamRunning;
      if not Result then Exit;
    end
    else
    begin
      Result := False;
      Exit;
    end;
  end;

  { Jalankan sebelum Inno mulai menghapus file. Jika ada komponen tertinggal, batalkan uninstall. }
  Code := -1;
  Started := RunPowerShellScript(ExpandConstant('{app}\installer\Uninstall-IDCamComponents.ps1'),
    '-InstallDirectory "' + ExpandConstant('{app}') + '"', Code);
  if (not Started) or (Code <> 0) then
  begin
    SuppressibleMsgBox(FmtMessage(CustomMessage('UninstallComponentsFailed'), [ExpandConstant('{%TEMP}\IDCam-uninstall-*.log')]),
      mbError, MB_OK, IDOK);
    Result := False;
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Purge: Boolean;
  DataDir: String;
begin
  if CurUninstallStep = usPostUninstall then
  begin
    { Data pengguna (%LOCALAPPDATA%\IDCam) dipertahankan kecuali pengguna memilih menghapus (atau /PURGEUSERDATA=1). }
    DataDir := ExpandConstant('{localappdata}\IDCam');
    if DirExists(DataDir) then
    begin
      Purge := ExpandConstant('{param:PURGEUSERDATA|0}') = '1';
      if (not Purge) and (not UninstallSilent) then
        Purge := SuppressibleMsgBox(FmtMessage(CustomMessage('UninstallKeepData'), [DataDir]),
          mbConfirmation, MB_YESNO or MB_DEFBUTTON2, IDNO) = IDYES;
      if Purge then DelTree(DataDir, True, True, True);
    end;
  end;
end;
