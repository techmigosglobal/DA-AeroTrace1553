#ifndef PackageRoot
  #error PackageRoot must point to a complete verified deployment folder
#endif
#ifndef OutputRoot
  #define OutputRoot "..\dist\installers"
#endif
#ifndef OutputBaseFilename
  #define OutputBaseFilename "AeroTrace1553-0.7.1-Bench-Setup-x64"
#endif
#ifndef AppVersion
  #define AppVersion "0.7.1"
#endif
#ifndef CompleteBundle
  #define CompleteBundle 0
#endif
#ifndef DocIntelExtension
  #define DocIntelExtension 0
#endif
#if CompleteBundle
  #if !FileExists(PackageRoot + "\complete-bundle-approved.json")
    #error Complete bundle requires actual redistribution and physical qualification receipts. Run package.ps1 -BundleMode complete.
  #endif
#endif
#ifndef CompressionLevel
  #define CompressionLevel "fast"
#endif

[Setup]
AppId=AeroTrace1553_Desktop
AppName=AeroTrace 1553
AppVersion={#AppVersion}
AppPublisher=AeroTrace
DefaultDirName={autopf64}\AeroTrace1553
UsePreviousAppDir=yes
DefaultGroupName=AeroTrace 1553
PrivilegesRequired=admin
ArchitecturesAllowed=x64os
ArchitecturesInstallIn64BitMode=x64os
MinVersion=10.0.17763
OutputDir={#OutputRoot}
OutputBaseFilename={#OutputBaseFilename}
Compression=lzma2/{#CompressionLevel}
SolidCompression=yes
LZMAUseSeparateProcess=yes
SetupIconFile={#PackageRoot}\aerotrace.ico
UninstallDisplayIcon={app}\AeroTrace1553.exe
WizardStyle=modern
WizardSmallImageFile=..\apps\desktop\icons\aerotrace.png
DisableProgramGroupPage=yes
DisableWelcomePage=no
LicenseFile=Bench-Use-Notice.txt
WizardSizePercent=118,145
DisableDirPage=no
CloseApplications=yes
RestartApplications=no
SetupLogging=yes
#if CompleteBundle
VersionInfoDescription=AeroTrace 1553 complete offline installer
#elif DocIntelExtension
VersionInfoDescription=AeroTrace 1553 review installer with AeroTrace Assistant support
#else
VersionInfoDescription=AeroTrace 1553 review installer - hardware qualification pending
#endif
VersionInfoProductName=AeroTrace 1553
VersionInfoVersion={#AppVersion}.0
VersionInfoTextVersion={#AppVersion}
VersionInfoProductVersion={#AppVersion}.0
VersionInfoProductTextVersion={#AppVersion}
InfoAfterFile={#PackageRoot}\Install-Notes.txt

[Files]
Source: "remove-previous-aerotrace.ps1"; Flags: dontcopy
Source: "Bench-Use-Notice.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#PackageRoot}\*"; DestDir: "{app}"; Excludes: "preferences.ini,Sessions\*,Diagnostics\*,test-results\*,__pycache__\*,complete-bundle-approved.json,*.ragpack"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\AeroTrace 1553"; Filename: "{app}\AeroTrace1553.exe"; WorkingDir: "{app}"; IconFilename: "{app}\aerotrace.ico"
Name: "{group}\Operator guide"; Filename: "{app}\docs\Operator-Guide.html"
Name: "{group}\Collect Diagnostics"; Filename: "{app}\Collect Diagnostics.cmd"; WorkingDir: "{app}"
Name: "{group}\Inspect DDC prerequisites"; Filename: "{sys}\WindowsPowerShell\v1.0\powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -File ""{app}\scripts\ddc-prerequisites.ps1"" -Mode Inspect"; WorkingDir: "{app}"
Name: "{autodesktop}\AeroTrace 1553"; Filename: "{app}\AeroTrace1553.exe"; IconFilename: "{app}\aerotrace.ico"

[Registry]
Root: HKLM; Subkey: "Software\Microsoft\Windows\CurrentVersion\App Paths\AeroTrace1553.exe"; ValueType: string; ValueName: ""; ValueData: "{app}\AeroTrace1553.exe"; Flags: uninsdeletekey

[Run]
Filename: "{app}\AeroTrace1553.exe"; Description: "Start AeroTrace 1553"; Flags: nowait postinstall skipifsilent; Check: CanLaunchApplication

; User data is outside {app}; no uninstall deletion rule targets recordings, profiles or logs.

[UninstallDelete]
; These private runtime trees contain generated Python caches, not user recordings.
Type: filesandordirs; Name: "{app}\document-runtime"
Type: filesandordirs; Name: "{app}\document-worker"
Type: filesandordirs; Name: "{app}\assistant-runtime"
Type: dirifempty; Name: "{app}"

[Code]
var
  DriverRestartRequired: Boolean;
  PreviousInstallDir: String;
  PreviousVersion: String;
  PreviousRegistered, AmbiguousRegistration, PerUserRegistration: Boolean;
  PreviousRemoved: Boolean;
  ResetPage: TInputOptionWizardPage;
  UpgradeMessage: String;
  StageLabels: array[0..4] of TNewStaticText;
  StageNames: array[0..4] of String;
  LogButton: TNewButton;
  ProgressText: TNewStaticText;
  DetailsButton: TNewButton;
  DetailsMemo: TNewMemo;
  LastFileStatus: String;
  PrerequisiteOutcome: String;
  SignalTimer: UINT_PTR;
  SignalImage: TBitmapImage;
  SignalPhase: Integer;
  SignalVisible: Boolean;
  SignalMotion: Boolean;
  SignalStage, InstallPercent: Integer;

function SetTimer(hWnd: HWND; nIDEvent: UINT_PTR; uElapse: UINT; lpTimerFunc: UINT_PTR): UINT_PTR;
  external 'SetTimer@user32.dll stdcall';
function KillTimer(hWnd: HWND; nIDEvent: UINT_PTR): Boolean;
  external 'KillTimer@user32.dll stdcall';
function SystemParametersInfo(Action, Param: UINT; var Value: LongWord; Flags: UINT): Boolean;
  external 'SystemParametersInfoW@user32.dll stdcall';

procedure StopSignalAnimation();
begin
  if SignalTimer <> 0 then begin
    KillTimer(0, SignalTimer);
    SignalTimer := 0;
  end;
end;

procedure DrawSignal();
var
  W, H, Center, Step, X, I, Marker, ProgressX, Radius, Halo: Integer;
begin
  if not SignalVisible or (SignalImage = nil) then exit;
  W := SignalImage.Width;
  H := SignalImage.Height;
  if (W < 16) or (H < 8) then exit;
  if SignalImage.Bitmap.Width <> W then SignalImage.Bitmap.Width := W;
  if SignalImage.Bitmap.Height <> H then SignalImage.Bitmap.Height := H;
  Center := H div 2;
  Step := W div 12;
  SignalImage.Bitmap.Canvas.Brush.Color := clWindow;
  SignalImage.Bitmap.Canvas.Pen.Color := clWindow;
  SignalImage.Bitmap.Canvas.Rectangle(0, 0, W, H);

  // Subtle base waveform
  SignalImage.Bitmap.Canvas.Pen.Color := $00DCD4C8;
  SignalImage.Bitmap.Canvas.Pen.Width := ScaleX(2);
  SignalImage.Bitmap.Canvas.MoveTo(0, Center);
  for I := 1 to 12 do begin
    X := I * Step;
    case I mod 6 of
      2: SignalImage.Bitmap.Canvas.LineTo(X, Center - ScaleY(4));
      3: SignalImage.Bitmap.Canvas.LineTo(X, Center + ScaleY(4));
    else
      SignalImage.Bitmap.Canvas.LineTo(X, Center);
    end;
  end;
  SignalImage.Bitmap.Canvas.LineTo(W, Center);

  // Completed progress highlight along the waveform
  Radius := ScaleX(3);
  ProgressX := Radius + ((W - 2 * Radius) * InstallPercent) div 100;
  SignalImage.Bitmap.Canvas.Pen.Color := $00436314;
  SignalImage.Bitmap.Canvas.MoveTo(0, Center);
  for I := 1 to 12 do begin
    X := I * Step;
    if X > ProgressX then break;
    case I mod 6 of
      2: SignalImage.Bitmap.Canvas.LineTo(X, Center - ScaleY(4));
      3: SignalImage.Bitmap.Canvas.LineTo(X, Center + ScaleY(4));
    else
      SignalImage.Bitmap.Canvas.LineTo(X, Center);
    end;
  end;
  if ProgressX > 0 then SignalImage.Bitmap.Canvas.LineTo(ProgressX, Center);

  Marker := ProgressX;
  if SignalTimer <> 0 then
    Marker := Radius + SignalPhase;

  // Soft outer halo + crisp AeroTrace green pulse dot
  Halo := ScaleX(6);
  SignalImage.Bitmap.Canvas.Pen.Color := $00D2EBDE;
  SignalImage.Bitmap.Canvas.Brush.Color := $00D2EBDE;
  SignalImage.Bitmap.Canvas.Ellipse(Marker - Halo, Center - Halo, Marker + Halo, Center + Halo);
  SignalImage.Bitmap.Canvas.Pen.Color := $00436314;
  SignalImage.Bitmap.Canvas.Brush.Color := $00436314;
  SignalImage.Bitmap.Canvas.Ellipse(Marker - Radius, Center - Radius, Marker + Radius, Center + Radius);
  SignalImage.Invalidate;
end;

function SetupMotionEnabled(): Boolean;
var
  Motion: LongWord;
begin
  Motion := 0;
  Result := (not WizardSilent) and SystemParametersInfo($1042, 0, Motion, 0) and (Motion <> 0);
end;

procedure SignalTimerProc(Arg1: HWND; Arg2: UINT; Arg3: UINT_PTR; Arg4: DWORD);
var
  Span, StepPx: Integer;
begin
  if (SignalTimer = 0) or (Arg3 <> SignalTimer) then exit;
  Span := SignalImage.Width - 2 * ScaleX(3);
  if Span <= 0 then exit;
  StepPx := ScaleX(1);
  if StepPx < 1 then StepPx := 1;
  SignalPhase := (SignalPhase + StepPx) mod Span;
  DrawSignal();
end;

procedure UpdateSignalAnimation();
begin
  if SignalVisible and SignalMotion and ((SignalStage = 2) or (SignalStage = 3)) then begin
    if SignalTimer = 0 then begin
      SignalPhase := 0;
      SignalTimer := SetTimer(0, 0, 60, CreateCallback(@SignalTimerProc));
    end;
  end else StopSignalAnimation();
  DrawSignal();
end;

procedure InitializeSignalAnimation();
begin
  if WizardSilent then exit;
  SignalMotion := SetupMotionEnabled();
  SignalImage := TBitmapImage.Create(WizardForm);
  SignalImage.Parent := WizardForm.InstallingPage;
  SignalImage.SetBounds(ProgressText.Left + ProgressText.Width - ScaleX(102), ProgressText.Top,
    ScaleX(102), ScaleY(22));
  ProgressText.Width := ProgressText.Width - ScaleX(112);
end;

procedure DeinitializeSetup();
begin
  SignalVisible := False;
  StopSignalAnimation();
end;

function CanLaunchApplication(): Boolean;
begin
  Result := not DriverRestartRequired;
end;

function NeedRestart(): Boolean;
begin
  Result := DriverRestartRequired;
end;

const
  AeroTraceRegistration = 'Software\Microsoft\Windows\CurrentVersion\Uninstall\AeroTrace1553_Desktop_is1';

procedure ReadPreviousInstallation();
var
  Root: Integer;
begin
  PreviousRegistered := RegKeyExists(HKLM64, AeroTraceRegistration) or RegKeyExists(HKLM32, AeroTraceRegistration);
  AmbiguousRegistration := RegKeyExists(HKLM64, AeroTraceRegistration) and RegKeyExists(HKLM32, AeroTraceRegistration);
  PerUserRegistration := RegKeyExists(HKCU, AeroTraceRegistration);
  if RegKeyExists(HKLM64, AeroTraceRegistration) then Root := HKLM64 else Root := HKLM32;
  RegQueryStringValue(Root, AeroTraceRegistration, 'InstallLocation', PreviousInstallDir);
  if PreviousInstallDir = '' then
    RegQueryStringValue(Root, AeroTraceRegistration, 'Inno Setup: App Path', PreviousInstallDir);
  RegQueryStringValue(Root, AeroTraceRegistration, 'DisplayVersion', PreviousVersion);
end;

function InitializeSetup(): Boolean;
var
  I: Integer;
begin
  Result := not WizardSilent;
  if not Result then
    for I := 1 to ParamCount do
      if CompareText(ParamStr(I), '/ACCEPTBENCHNOTICE={#AppVersion}') = 0 then
        Result := True;
  if not Result then
    Log('Unattended setup requires /ACCEPTBENCHNOTICE={#AppVersion}.');
  ReadPreviousInstallation();
end;

function UpdateReadyMemo(Space, NewLine, MemoUserInfoInfo, MemoDirInfo, MemoTypeInfo,
  MemoComponentsInfo, MemoGroupInfo, MemoTasksInfo: String): String;
begin
  Result := MemoDirInfo + NewLine + NewLine;
  if PreviousRegistered then
    Result := Result + 'Replace AeroTrace ' + PreviousVersion + NewLine + Space + PreviousInstallDir + NewLine +
      Space + 'Setup will remove this version before installing. Stop and save any recording, then exit AeroTrace.' + NewLine
  else
    Result := Result + 'Install AeroTrace {#AppVersion}' + NewLine;
  Result := Result + NewLine + 'Recordings, imported ICDs and profiles remain in their existing locations.';
#if DocIntelExtension
  Result := Result + NewLine + NewLine + 'Install the separate AeroTrace Assistant .ragpack from Help & Diagnostics after setup.';
#endif
end;

function NextButtonClick(CurPageID: Integer): Boolean;
begin
  Result := True;
  if (CurPageID = wpSelectDir) or (CurPageID = wpReady) then begin
    Result := (PreviousInstallDir = '') or
      (CompareText(RemoveBackslashUnlessRoot(WizardDirValue), RemoveBackslashUnlessRoot(PreviousInstallDir)) = 0);
    if not Result then begin
      Log('Use the registered destination for replacement. Remove the old version separately to relocate.');
      if not WizardSilent then
        MsgBox('Use the registered AeroTrace location for this replacement. To relocate, remove the old version through Installed apps first and keep your preferences and data.', mbInformation, MB_OK);
    end;
  end;
end;

procedure UpgradeOutput(const S: String; const Error, FirstLine: Boolean);
begin
  Log(S);
  if Trim(S) <> '' then UpgradeMessage := S;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Parameters, Target: String;
  ResultCode: Integer;
begin
  Result := '';
  Log('AeroTrace stage: prepare');
  WizardForm.PreparingLabel.Caption := 'Prepare · checking the installation destination';
  WizardForm.Update;
  if AmbiguousRegistration or PerUserRegistration then begin
    Result := 'Resolve multiple or per-user AeroTrace registrations through Windows Installed apps, then run setup again.';
    Exit;
  end;
  Target := RemoveBackslashUnlessRoot(WizardDirValue);
  if not PreviousRegistered then begin
    if FileExists(AddBackslash(Target) + 'AeroTrace1553.exe') or
       DirExists(AddBackslash(Target) + 'document-runtime') or
       DirExists(AddBackslash(Target) + 'document-worker') or
       DirExists(AddBackslash(Target) + 'providers') or
       DirExists(AddBackslash(Target) + 'helpers') then
      Result := 'AeroTrace application files already exist at this unregistered location. Choose a clean destination and retain any user data.';
    Exit;
  end;
  if PreviousRemoved then Exit;
  if PreviousInstallDir = '' then begin
    Result := 'The registered installation location is missing. Repair or remove the old version through Windows Installed apps.';
    Exit;
  end;
  Log('AeroTrace stage: remove previous version');
  WizardForm.PreparingLabel.Caption := 'Remove previous version · AeroTrace ' + PreviousVersion;
  WizardForm.Update;
  ExtractTemporaryFile('remove-previous-aerotrace.ps1');
  Parameters := '-NoProfile -NonInteractive -ExecutionPolicy Bypass -File "' +
    ExpandConstant('{tmp}\remove-previous-aerotrace.ps1') + '" -NewVersion {#AppVersion} -InstallDirectory "' + Target + '"';
  if not WizardSilent then Parameters := Parameters + ' -ShowProgress';
  UpgradeMessage := '';
  if not ExecAndLogOutput(ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'),
    Parameters, ExpandConstant('{tmp}'), SW_SHOWNORMAL, ewWaitUntilTerminated, ResultCode, @UpgradeOutput) then begin
    Result := 'Could not start the previous-version check. Review the setup log.';
    Exit;
  end;
  if ResultCode <> 0 then begin
    NeedsRestart := ResultCode = 30;
    Result := UpgradeMessage;
    if Result = '' then Result := 'The previous version could not be removed. Review the setup log.';
    Exit;
  end;
  PreviousRemoved := True;
end;

procedure OpenSetupLog(Sender: TObject);
var
  ResultCode: Integer;
begin
  ShellExecAsOriginalUser('open', ExpandConstant('{log}'), '', '', SW_SHOWNORMAL, ewNoWait, ResultCode);
end;

procedure ShowStage(Current: Integer);
var
  I: Integer;
  Prefix: String;
begin
  for I := 0 to 4 do begin
    Prefix := '     ';
    if I < Current then Prefix := 'Done · '
    else if I = Current then Prefix := 'Now · ';
    if (I = 1) and not PreviousRegistered and (I < Current) then Prefix := 'Skip - ';
    StageLabels[I].Caption := Prefix + StageNames[I];
    StageLabels[I].Font.Style := [];
    if I = Current then StageLabels[I].Font.Style := [fsBold];
  end;
  SignalStage := Current;
  UpdateSignalAnimation();
end;

procedure ToggleDetails(Sender: TObject);
begin
  DetailsMemo.Visible := not DetailsMemo.Visible;
  if DetailsMemo.Visible then DetailsButton.Caption := 'Hide &details'
  else DetailsButton.Caption := 'Show &details';
end;

procedure InitializeWizard();
var
  I, StageTop: Integer;
begin
  ResetPage := CreateInputOptionPage(wpSelectDir, 'AeroTrace configuration', 'Choose whether to reset your setup',
    'Generated caches are cleared during upgrade. The optional reset backs up the profile, drafts, and preferences in Documents\AeroSpace\Profile Backups.', False, False);
  ResetPage.Add('Back up and reset mappings, drafts, and preferences');
  ProgressText := TNewStaticText.Create(WizardForm);
  ProgressText.Parent := WizardForm.InstallingPage;
  ProgressText.SetBounds(WizardForm.ProgressGauge.Left, WizardForm.ProgressGauge.Top + WizardForm.ProgressGauge.Height + ScaleY(10), WizardForm.ProgressGauge.Width, ScaleY(24));
  ProgressText.AutoSize := False;
  ProgressText.Caption := 'Preparing installation';
  InitializeSignalAnimation();
  DetailsButton := TNewButton.Create(WizardForm);
  DetailsButton.Parent := WizardForm.InstallingPage;
  StageNames[0] := 'Prepare';
  if PreviousRegistered then StageNames[1] := 'Remove previous version'
  else StageNames[1] := 'Remove previous version (fresh install)';
  StageNames[2] := 'Install';
  StageNames[3] := 'Verify DDC prerequisites';
  StageNames[4] := 'Finish';
  StageTop := ProgressText.Top + ScaleY(24);
  for I := 0 to 4 do begin
    StageLabels[I] := TNewStaticText.Create(WizardForm);
    StageLabels[I].Parent := WizardForm.InstallingPage;
    StageLabels[I].SetBounds(ProgressText.Left, StageTop + ScaleY(15 * I), ScaleX(360), ScaleY(15));
  end;
  ShowStage(0);
  DetailsButton.SetBounds(ProgressText.Left, StageTop + ScaleY(80), ScaleX(106), ScaleY(24));
  DetailsButton.Caption := 'Show &details';
  DetailsButton.OnClick := @ToggleDetails;
  LogButton := TNewButton.Create(WizardForm);
  LogButton.Parent := WizardForm.InstallingPage;
  LogButton.SetBounds(DetailsButton.Left + DetailsButton.Width + ScaleX(8), DetailsButton.Top, ScaleX(106), ScaleY(24));
  LogButton.Caption := 'Open setup &log';
  LogButton.OnClick := @OpenSetupLog;
  DetailsMemo := TNewMemo.Create(WizardForm);
  DetailsMemo.Parent := WizardForm.InstallingPage;
  DetailsMemo.SetBounds(ProgressText.Left, DetailsButton.Top + ScaleY(30), WizardForm.ProgressGauge.Width,
    WizardForm.InstallingPage.ClientHeight - DetailsButton.Top - ScaleY(36));
  DetailsMemo.ScrollBars := ssVertical;
  DetailsMemo.ReadOnly := True;
  DetailsMemo.Visible := False;
  if PreviousInstallDir <> '' then WizardForm.DirEdit.Text := PreviousInstallDir;
end;

function ShouldSkipPage(PageID: Integer): Boolean;
begin
  Result := (PageID = ResetPage.ID) and (not PreviousRegistered or WizardSilent);
end;

procedure CleanupLocalData(Mode: String; ResetConfig: Boolean);
var
  Parameters: String;
  Code: Integer;
  Started: Boolean;
begin
  Parameters := '-NoProfile -NonInteractive -ExecutionPolicy Bypass -File "' +
    ExpandConstant('{app}\scripts\cleanup-local-data.ps1') + '" -Mode ' + Mode;
  if ResetConfig then Parameters := Parameters + ' -ResetConfig';
  if Mode = 'Uninstall' then
    Started := Exec(ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'), Parameters,
      ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, Code)
  else
    Started := ExecAsOriginalUser(ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'), Parameters,
      ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, Code);
  if not Started or (Code <> 0) then begin
    Log('AeroTrace local data cleanup did not finish.');
    if (Mode = 'Upgrade') and not WizardSilent then
      MsgBox('AeroTrace installed. Local data cleanup did not finish. Review the setup log.', mbInformation, MB_OK);
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  I: Integer;
  ResetConfig: Boolean;
begin
  if CurUninstallStep <> usUninstall then exit;
  for I := 1 to ParamCount do
    if CompareText(ParamStr(I), '/NOCLEANLOCALDATA') = 0 then exit;
  ResetConfig := False;
  if not UninstallSilent then
    ResetConfig := MsgBox('Back up and remove AeroTrace mappings, drafts, and preferences for this Windows user?',
      mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES;
  CleanupLocalData('Uninstall', ResetConfig);
end;

procedure CurInstallProgressChanged(CurProgress, MaxProgress: Integer);
var
  FileStatus: String;
begin
  if (SignalStage = 2) and (MaxProgress > 0) and
     (InstallPercent <> (Int64(CurProgress) * 100) div MaxProgress) then begin
    InstallPercent := (Int64(CurProgress) * 100) div MaxProgress;
    ProgressText.Caption := 'Installing application files (' + IntToStr(InstallPercent) + '%)';
    DrawSignal();
  end;
  FileStatus := WizardForm.StatusLabel.Caption + ' ' + WizardForm.FilenameLabel.Caption;
  if FileStatus <> LastFileStatus then begin
    LastFileStatus := FileStatus;
    if DetailsMemo.Lines.Count >= 200 then DetailsMemo.Lines.Delete(0);
    DetailsMemo.Lines.Add(FileStatus);
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  ResultCode: Integer;
  Parameters: String;
begin
  if CurStep = ssInstall then begin
    ProgressText.Caption := 'Installing application files (0%)';
    ShowStage(2);
  end;
  if CurStep = ssPostInstall then begin
    if PreviousRegistered then CleanupLocalData('Upgrade', ResetPage.Values[0] and not WizardSilent);
    InstallPercent := 100;
    Log('AeroTrace stage: verify DDC prerequisites');
    ShowStage(3);
    ProgressText.Caption := 'Files installed. Checking DDC prerequisites…';
    DetailsMemo.Lines.Add('Application files installed. Checking DDC prerequisites.');
    WizardForm.Update;
    Parameters := '-NoProfile -ExecutionPolicy Bypass -File "' + ExpandConstant('{app}\scripts\ddc-prerequisites.ps1') + '"';
#if CompleteBundle
    Parameters := Parameters + ' -Mode InstallMissing -Apply';
#else
    Parameters := Parameters + ' -Mode Inspect';
#endif
    if not Exec(ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'), Parameters, ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, ResultCode) then begin
      PrerequisiteOutcome := 'DDC prerequisite inspection could not start.';
      DetailsMemo.Lines.Add(PrerequisiteOutcome);
      Log('DDC prerequisite inspection could not start. No driver readiness is claimed.');
      if not WizardSilent then MsgBox('DDC prerequisite inspection could not start. Open Inspect DDC prerequisites from the Start menu. Existing vendor drivers were not changed by this installer.', mbInformation, MB_OK);
    end else if ResultCode = 3010 then begin
      DriverRestartRequired := True;
      PrerequisiteOutcome := 'A DDC driver restart is required.';
      DetailsMemo.Lines.Add(PrerequisiteOutcome);
      Log('DDC driver reports restart required. Hardware remains unavailable until restart and reinspection.');
    end else if ResultCode <> 0 then begin
      PrerequisiteOutcome := 'DDC prerequisites require attention. See Inspect DDC prerequisites in Start.';
      DetailsMemo.Lines.Add(PrerequisiteOutcome);
      Log('DDC prerequisites require attention. Receipt exit code: ' + IntToStr(ResultCode));
    end else begin
      PrerequisiteOutcome := 'DDC prerequisite inspection completed. Verify hardware readiness in Device Setup.';
      DetailsMemo.Lines.Add(PrerequisiteOutcome);
    end;
    ProgressText.Caption := PrerequisiteOutcome;
    Log('AeroTrace stage: ready');
    ShowStage(4);
  end;
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  SignalVisible := (CurPageID = wpInstalling) and not WizardSilent;
  UpdateSignalAnimation();
  if (CurPageID = wpFinished) and (PrerequisiteOutcome <> '') then
    WizardForm.FinishedLabel.Caption := WizardForm.FinishedLabel.Caption + #13#10#13#10 + PrerequisiteOutcome;
#if DocIntelExtension
  if CurPageID = wpFinished then
    WizardForm.FinishedLabel.Caption := WizardForm.FinishedLabel.Caption + #13#10#13#10 +
      'To add AeroTrace Assistant, open Help && Diagnostics in AeroTrace and load the separate .ragpack.';
#endif
end;
