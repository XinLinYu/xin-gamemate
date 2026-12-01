; Xin GameMate — Windows 11 x64 User-Scope Inno Setup 6 Installer
; Implements ADR 0013 (per-user %LOCALAPPDATA%\Programs\XinGameMate, zero UAC,
; graceful host exit, running-game Overlay DLL lock protection, surgical Vulkan
; LoaderSettings cleanup, and safe preserve-by-default uninstall) and ADR 0014
; (default in-place overwrite upgrade; necessary uninstall-then-install with
; explicit user confirmation and cancel option).

#ifndef MyAppVersion
  #define MyAppVersion "1.3.0"
#endif
#ifndef CleanUninstallBelowVersion
  #define CleanUninstallBelowVersion "1.0.0"
#endif
#ifndef MySourceDir
  #define MySourceDir "..\out\packages\staging"
#endif
#ifndef MyOutputDir
  #define MyOutputDir "..\out\packages"
#endif
#ifndef MyOutputBaseFilename
  #define MyOutputBaseFilename "XinGameMate-Setup-" + MyAppVersion + "-x64"
#endif

[Setup]
AppId={{B48C2E6F-9A7D-4C2B-8E5A-3F1D6C90A7E2}
AppName=Xin GameMate
AppVersion={#MyAppVersion}
AppVerName=Xin GameMate {#MyAppVersion}
AppPublisher=Xinlindeyu
DefaultDirName={localappdata}\Programs\XinGameMate
DefaultGroupName=Xin GameMate
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.22000
OutputDir={#MyOutputDir}
OutputBaseFilename={#MyOutputBaseFilename}
SetupIconFile=..\native\resources\xingamemate.ico
UninstallDisplayIcon={app}\XinGameMate.exe
UninstallDisplayName=Xin GameMate
Compression=lzma2/normal
SolidCompression=yes
WizardStyle=modern
CloseApplications=no
RestartApplications=no
DirExistsWarning=no
UsePreviousAppDir=yes
CreateUninstallRegKey=not IsNoRegistry
VersionInfoVersion=1.3.0.0
VersionInfoTextVersion={#MyAppVersion}
VersionInfoCompany=Xinlindeyu
VersionInfoProductName=Xin GameMate
VersionInfoProductVersion=1.3.0.0
VersionInfoProductTextVersion={#MyAppVersion}
VersionInfoDescription=Xin GameMate 安装程序

[Languages]
Name: "chinesesimplified"; MessagesFile: "ChineseSimplified.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

[Files]
; No restartreplace: locked Overlay DLL is explicitly checked upfront so a running
; game is never force-killed and old/new protocol versions are never mixed.
Source: "{#MySourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\Xin GameMate"; Filename: "{app}\XinGameMate.exe"; Check: not IsNoRegistry
Name: "{autodesktop}\Xin GameMate"; Filename: "{app}\XinGameMate.exe"; Tasks: desktopicon; Check: not IsNoRegistry

[Run]
Filename: "{app}\XinGameMate.exe"; Description: "{cm:LaunchProgram,Xin GameMate}"; Flags: nowait postinstall skipifsilent

[Code]
const
  GM_GENERIC_READ = $80000000;
  GM_GENERIC_WRITE = $40000000;
  GM_OPEN_EXISTING = 3;
  GM_FILE_ATTRIBUTE_NORMAL = $80;
  GM_INVALID_HANDLE_VALUE = $FFFFFFFF;
  GM_SYNCHRONIZE = $00100000;
  GM_PROCESS_QUERY_LIMITED_INFORMATION = $1000;
  GM_WAIT_OBJECT_0 = 0;
  GM_UNINSTALL_REG_KEY = 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\{B48C2E6F-9A7D-4C2B-8E5A-3F1D6C90A7E2}_is1';

function RegisterWindowMessageW(lpString: string): Cardinal;
  external 'RegisterWindowMessageW@user32.dll stdcall';
function FindWindowExW(hwndParent, hwndChildAfter: HWND; lpszClass: string; lpszWindow: LongInt): HWND;
  external 'FindWindowExW@user32.dll stdcall';
function PostMessageW(hWnd: HWND; Msg: Cardinal; wParam, lParam: LongInt): BOOL;
  external 'PostMessageW@user32.dll stdcall';
function GetWindowThreadProcessId(hWnd: HWND; var lpdwProcessId: Cardinal): Cardinal;
  external 'GetWindowThreadProcessId@user32.dll stdcall';
function OpenProcess(dwDesiredAccess: Cardinal; bInheritHandle: BOOL; dwProcessId: Cardinal): THandle;
  external 'OpenProcess@kernel32.dll stdcall';
function QueryFullProcessImageNameW(hProcess: THandle; dwFlags: Cardinal; lpExeName: string; var lpdwSize: Cardinal): BOOL;
  external 'QueryFullProcessImageNameW@kernel32.dll stdcall';
function WaitForSingleObject(hHandle: THandle; dwMilliseconds: Cardinal): Cardinal;
  external 'WaitForSingleObject@kernel32.dll stdcall';
function CloseHandle(hObject: THandle): BOOL;
  external 'CloseHandle@kernel32.dll stdcall';
function CreateFileW(lpFileName: string; dwDesiredAccess, dwShareMode: Cardinal; lpSecurityAttributes: LongInt;
  dwCreationDisposition, dwFlagsAndAttributes: Cardinal; hTemplateFile: THandle): THandle;
  external 'CreateFileW@kernel32.dll stdcall';

var
  GPurgeUserData: Boolean;
  GCustomDataDir: string;
  GNoRegistryCleanup: Boolean;
  GForceCleanInstall: Boolean;
  GOverrideOldDir: string;
  GOverrideOldVersion: string;
  GOverrideOldUninstaller: string;
  GCleanUninstallConfirmed: Boolean;

function GetCmdSwitchValue(const Prefix: string; var Value: string): Boolean;
var
  I: Integer;
  Arg, UpperPrefix: string;
begin
  Result := False;
  Value := '';
  UpperPrefix := UpperCase(Prefix);
  for I := 1 to ParamCount do
  begin
    Arg := ParamStr(I);
    if Copy(UpperCase(Arg), 1, Length(UpperPrefix)) = UpperPrefix then
    begin
      Value := Copy(Arg, Length(Prefix) + 1, MaxInt);
      if (Length(Value) >= 2) and (Value[1] = '"') and (Value[Length(Value)] = '"') then
        Value := Copy(Value, 2, Length(Value) - 2);
      Result := True;
      Exit;
    end;
  end;
end;

function HasCmdSwitch(const SwitchName: string): Boolean;
var
  I: Integer;
begin
  Result := False;
  for I := 1 to ParamCount do
  begin
    if CompareText(ParamStr(I), SwitchName) = 0 then
    begin
      Result := True;
      Exit;
    end;
  end;
end;

function IsNoRegistry(): Boolean;
begin
  Result := HasCmdSwitch('/NOREGISTRY');
end;

function EffectiveDataDir(): string;
begin
  if GCustomDataDir <> '' then
    Result := RemoveBackslashUnlessRoot(GCustomDataDir)
  else
    Result := RemoveBackslashUnlessRoot(ExpandConstant('{localappdata}\XinGameMate'));
end;

function IsFileLocked(const FilePath: string): Boolean;
var
  H: THandle;
begin
  Result := False;
  if not FileExists(FilePath) then Exit;
  H := CreateFileW(FilePath, GM_GENERIC_READ or GM_GENERIC_WRITE, 0, 0, GM_OPEN_EXISTING, GM_FILE_ATTRIBUTE_NORMAL, 0);
  if H = GM_INVALID_HANDLE_VALUE then
    Result := True
  else
    CloseHandle(H);
end;

function GetProcessImagePath(Pid: Cardinal): string;
var
  H: THandle;
  Buf: string;
  Len: Cardinal;
begin
  Result := '';
  H := OpenProcess(GM_PROCESS_QUERY_LIMITED_INFORMATION, False, Pid);
  if H = 0 then Exit;
  try
    SetLength(Buf, 1024);
    Len := Length(Buf);
    if QueryFullProcessImageNameW(H, 0, Buf, Len) then
      Result := Copy(Buf, 1, Len);
  finally
    CloseHandle(H);
  end;
end;

function GracefullyCloseHost(const TargetDir: string; IsSilent: Boolean): Boolean;
var
  QuitMsg, Pid: Cardinal;
  Wnd, Proc: THandle;
  ExePath, NormTarget: string;
  MatchAny, ShouldClose: Boolean;
  Attempts: Integer;
begin
  Result := True;
  QuitMsg := RegisterWindowMessageW('XinGameMate.GracefulQuit');
  NormTarget := LowerCase(AddBackslash(TargetDir));
  MatchAny := (GCustomDataDir = '');

  for Attempts := 1 to 3 do
  begin
    Wnd := FindWindowExW(0, 0, 'XinGameMate.MainWindow', 0);
    while Wnd <> 0 do
    begin
      Pid := 0;
      GetWindowThreadProcessId(Wnd, Pid);
      if Pid <> 0 then
      begin
        ExePath := LowerCase(GetProcessImagePath(Pid));
        ShouldClose := (Pos(NormTarget, ExePath) = 1) or
                       (MatchAny and (ExtractFileName(ExePath) = 'xingamemate.exe'));
        if ShouldClose then
        begin
          Proc := OpenProcess(GM_SYNCHRONIZE, False, Pid);
          try
            PostMessageW(Wnd, QuitMsg, 0, 0);
            if Proc <> 0 then
            begin
              if WaitForSingleObject(Proc, 12000) <> GM_WAIT_OBJECT_0 then
              begin
                if IsSilent then
                begin
                  Result := False;
                  Exit;
                end;
                if MsgBox('检测到 Xin GameMate 正在运行，自动优雅退出超时。' + #13#10#13#10 +
                          '请先从系统托盘右键选择「彻底退出」（以安全保存正在进行的 AI 对话），再点击「重试」继续。',
                          mbError, MB_RETRYCANCEL) = IDCANCEL then
                begin
                  Result := False;
                  Exit;
                end;
              end;
            end;
          finally
            if Proc <> 0 then CloseHandle(Proc);
          end;
          Sleep(600);
        end;
      end;
      Wnd := FindWindowExW(0, Wnd, 'XinGameMate.MainWindow', 0);
    end;

    if not IsFileLocked(AddBackslash(TargetDir) + 'XinGameMate.exe') and
       not IsFileLocked(AddBackslash(TargetDir) + 'XinGameMate.dll') then
      Exit;
    Sleep(400);
  end;
end;

function EnsureFilesUnlocked(const TargetDir: string; IsSilent: Boolean): Boolean;
var
  OverlayDll, OverlayX86Dll, HelperX86Exe, HostDll, HostExe: string;
  Locked, OverlayLocked: Boolean;
begin
  Result := True;
  OverlayDll := AddBackslash(TargetDir) + 'XinGameMate.Overlay.dll';
  OverlayX86Dll := AddBackslash(TargetDir) + 'XinGameMate.Overlay.x86.dll';
  HelperX86Exe := AddBackslash(TargetDir) + 'XinGameMate.OverlayHelper.x86.exe';
  HostDll := AddBackslash(TargetDir) + 'XinGameMate.dll';
  HostExe := AddBackslash(TargetDir) + 'XinGameMate.exe';

  while True do
  begin
    OverlayLocked := IsFileLocked(OverlayDll) or IsFileLocked(OverlayX86Dll);
    Locked := OverlayLocked or IsFileLocked(HelperX86Exe) or IsFileLocked(HostDll) or IsFileLocked(HostExe);
    if not Locked then Exit;
    if IsSilent then
    begin
      Result := False;
      Exit;
    end;
    if OverlayLocked then
    begin
      if MsgBox('检测到仍有正在运行的游戏占用了 Xin GameMate 覆盖组件（XinGameMate.Overlay.dll / XinGameMate.Overlay.x86.dll）。' + #13#10#13#10 +
                '为避免影响正在游玩的游戏或导致覆盖组件版本错配，请先正常退出对应游戏，再点击「重试」继续；或点击「取消」中止操作。',
                mbError, MB_RETRYCANCEL) = IDCANCEL then
      begin
        Result := False;
        Exit;
      end;
    end
    else
    begin
      if MsgBox('检测到 Xin GameMate 程序文件仍被占用，请先关闭相关进程后点击「重试」继续。',
                mbError, MB_RETRYCANCEL) = IDCANCEL then
      begin
        Result := False;
        Exit;
      end;
    end;
    GracefullyCloseHost(TargetDir, IsSilent);
  end;
end;

function NormalizePathForCompare(const P: string): string;
begin
  Result := LowerCase(RemoveBackslashUnlessRoot(Trim(P)));
end;

function ParseVersionParts(const Ver: string; var Major, Minor, Patch: Integer): Boolean;
var
  S, Part: string;
  Idx, DotPos, Val: Integer;
begin
  Result := False;
  Major := 0;
  Minor := 0;
  Patch := 0;
  S := Trim(Ver);
  if S = '' then Exit;
  if (S[1] = 'v') or (S[1] = 'V') then Delete(S, 1, 1);
  Idx := Pos('+', S);
  if Idx > 0 then S := Copy(S, 1, Idx - 1);
  Idx := Pos('-', S);
  if Idx > 0 then S := Copy(S, 1, Idx - 1);
  if S = '' then Exit;

  DotPos := Pos('.', S);
  if DotPos = 0 then
  begin
    Val := StrToIntDef(S, -1);
    if Val < 0 then Exit;
    Major := Val;
    Result := True;
    Exit;
  end;
  Part := Copy(S, 1, DotPos - 1);
  Val := StrToIntDef(Part, -1);
  if Val < 0 then Exit;
  Major := Val;
  Delete(S, 1, DotPos);

  DotPos := Pos('.', S);
  if DotPos = 0 then
  begin
    Val := StrToIntDef(S, -1);
    if Val < 0 then Exit;
    Minor := Val;
    Result := True;
    Exit;
  end;
  Part := Copy(S, 1, DotPos - 1);
  Val := StrToIntDef(Part, -1);
  if Val < 0 then Exit;
  Minor := Val;
  Delete(S, 1, DotPos);

  DotPos := Pos('.', S);
  if DotPos > 0 then S := Copy(S, 1, DotPos - 1);
  Val := StrToIntDef(S, -1);
  if Val < 0 then Exit;
  Patch := Val;
  Result := True;
end;

function CompareVersionCore(const A, B: string): Integer;
var
  AMaj, AMin, APat, BMaj, BMin, BPat: Integer;
begin
  Result := 0;
  if (not ParseVersionParts(A, AMaj, AMin, APat)) or
     (not ParseVersionParts(B, BMaj, BMin, BPat)) then
    Exit;
  if AMaj <> BMaj then
  begin
    if AMaj < BMaj then Result := -1 else Result := 1;
    Exit;
  end;
  if AMin <> BMin then
  begin
    if AMin < BMin then Result := -1 else Result := 1;
    Exit;
  end;
  if APat <> BPat then
  begin
    if APat < BPat then Result := -1 else Result := 1;
    Exit;
  end;
end;

function ExtractExeFromCommand(const CmdLine: string): string;
var
  S: string;
  EndQuote, SpacePos: Integer;
begin
  Result := '';
  S := Trim(CmdLine);
  if S = '' then Exit;
  if S[1] = '"' then
  begin
    Delete(S, 1, 1);
    EndQuote := Pos('"', S);
    if EndQuote > 0 then
      Result := Copy(S, 1, EndQuote - 1)
    else
      Result := S;
  end
  else
  begin
    SpacePos := Pos(' ', S);
    if SpacePos > 0 then
      Result := Copy(S, 1, SpacePos - 1)
    else
      Result := S;
  end;
end;

function ReadExistingInstallInfo(var OldDir, OldVersion, OldUninstaller: string): Boolean;
var
  RegDir, RegVer, RegUninst: string;
begin
  Result := False;
  OldDir := '';
  OldVersion := '';
  OldUninstaller := '';

  // Support explicit isolated test overrides without touching real HKCU entries.
  if (GOverrideOldDir <> '') or (GOverrideOldVersion <> '') or (GOverrideOldUninstaller <> '') then
  begin
    OldDir := RemoveBackslashUnlessRoot(GOverrideOldDir);
    OldVersion := Trim(GOverrideOldVersion);
    OldUninstaller := Trim(GOverrideOldUninstaller);
    if (OldUninstaller = '') and (OldDir <> '') then
      OldUninstaller := AddBackslash(OldDir) + 'unins000.exe';
    Result := (OldDir <> '') or (OldUninstaller <> '');
    Exit;
  end;

  if GNoRegistryCleanup then Exit;

  if RegKeyExists(HKCU, GM_UNINSTALL_REG_KEY) then
  begin
    if not RegQueryStringValue(HKCU, GM_UNINSTALL_REG_KEY, 'InstallLocation', RegDir) then
      RegQueryStringValue(HKCU, GM_UNINSTALL_REG_KEY, 'Inno Setup: App Path', RegDir);
    RegQueryStringValue(HKCU, GM_UNINSTALL_REG_KEY, 'DisplayVersion', RegVer);
    if not RegQueryStringValue(HKCU, GM_UNINSTALL_REG_KEY, 'UninstallString', RegUninst) then
      RegQueryStringValue(HKCU, GM_UNINSTALL_REG_KEY, 'QuietUninstallString', RegUninst);

    OldDir := RemoveBackslashUnlessRoot(Trim(RegDir));
    OldVersion := Trim(RegVer);
    OldUninstaller := ExtractExeFromCommand(RegUninst);
    if (OldUninstaller = '') and (OldDir <> '') then
      OldUninstaller := AddBackslash(OldDir) + 'unins000.exe';
    if (OldDir = '') and (OldUninstaller <> '') then
      OldDir := RemoveBackslashUnlessRoot(ExtractFileDir(OldUninstaller));
    Result := (OldDir <> '') and (DirExists(OldDir) or FileExists(OldUninstaller));
  end;
end;

function NeedsCleanUninstall(const OldDir, OldVersion, NewDir, NewVersion: string; var Reason: string): Boolean;
var
  OldMaj, OldMin, OldPat, NewMaj, NewMin, NewPat: Integer;
begin
  Result := False;
  Reason := '';

  if GForceCleanInstall then
  begin
    Reason := '已请求执行先卸载旧版再安装的清洁升级。';
    Result := True;
    Exit;
  end;

  if (OldDir <> '') and (NormalizePathForCompare(OldDir) <> NormalizePathForCompare(NewDir)) then
  begin
    Reason := '新安装目录与当前已安装目录不同，为避免残留旧程序或覆盖层路径冲突，需要先卸载原目录中的旧版本。';
    Result := True;
    Exit;
  end;

  if (OldVersion <> '') and
     ParseVersionParts(OldVersion, OldMaj, OldMin, OldPat) and
     ParseVersionParts(NewVersion, NewMaj, NewMin, NewPat) then
  begin
    if OldMaj <> NewMaj then
    begin
      Reason := '检测到跨大版本升级（v' + OldVersion + ' -> v' + NewVersion + '），需要先卸载旧版程序文件再安装新版本。';
      Result := True;
      Exit;
    end;
    if CompareVersionCore(OldVersion, '{#CleanUninstallBelowVersion}') < 0 then
    begin
      Reason := '当前旧版本（v' + OldVersion + '）低于直接覆盖升级最低基线（v{#CleanUninstallBelowVersion}），需要先卸载旧版再安装。';
      Result := True;
      Exit;
    end;
  end;
end;

function PromptCleanUninstall(const OldDir, NewDir, Reason: string): Boolean;
var
  PromptText: string;
begin
  PromptText :=
    '检测到本机已安装旧版 Xin GameMate，本次升级需要先卸载旧版程序文件，再安装新版本（v{#MyAppVersion}）。' + #13#10#13#10 +
    '原因：' + Reason + #13#10#13#10 +
    '旧版目录：' + OldDir + #13#10 +
    '目标目录：' + NewDir + #13#10#13#10 +
    '您的全部个人资料（游戏库、待办备忘、AI 对话、模型配置及网页登录态）与游戏本体、存档均会完整保留。' + #13#10#13#10 +
    '是否先卸载旧版并继续安装？点击「否」可立即取消，不会改动现有软件。';
  Result := SuppressibleMsgBox(PromptText, mbConfirmation, MB_YESNO or MB_DEFBUTTON2, IDYES) = IDYES;
end;

function RunOldUninstaller(const OldDir, OldUninstaller: string; IsSilent: Boolean): Boolean;
var
  Params, OldExe: string;
  ResultCode, Waited: Integer;
begin
  Result := False;
  if OldDir <> '' then
  begin
    if not GracefullyCloseHost(OldDir, IsSilent) then Exit;
    if not EnsureFilesUnlocked(OldDir, IsSilent) then Exit;
  end;

  if (OldUninstaller = '') or (not FileExists(OldUninstaller)) then
  begin
    Result := True;
    Exit;
  end;

  // Always preserve user data during upgrade uninstall (never pass /PURGEDATA).
  Params := '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART';
  if GCustomDataDir <> '' then
    Params := Params + ' /DATADIR="' + GCustomDataDir + '"';
  if GNoRegistryCleanup then
    Params := Params + ' /NOREGISTRY';

  if not Exec(OldUninstaller, Params, '', SW_HIDE, ewWaitUntilTerminated, ResultCode) then
    Exit;
  if ResultCode <> 0 then
    Exit;

  // Wait for Inno uninstaller's detached temp cleanup process to finish removing old binaries.
  OldExe := '';
  if OldDir <> '' then
    OldExe := AddBackslash(OldDir) + 'XinGameMate.exe';
  Waited := 0;
  while (Waited < 10000) and (((OldExe <> '') and FileExists(OldExe)) or FileExists(OldUninstaller)) do
  begin
    Sleep(200);
    Waited := Waited + 200;
  end;

  if (OldExe <> '') and FileExists(OldExe) then
    Exit;

  Result := True;
end;

function InitializeSetup(): Boolean;
begin
  GetCmdSwitchValue('/DATADIR=', GCustomDataDir);
  GNoRegistryCleanup := HasCmdSwitch('/NOREGISTRY');
  GForceCleanInstall := HasCmdSwitch('/CLEANINSTALL');
  GetCmdSwitchValue('/OLDDIR=', GOverrideOldDir);
  GetCmdSwitchValue('/OLDVERSION=', GOverrideOldVersion);
  GetCmdSwitchValue('/OLDUNINSTALLER=', GOverrideOldUninstaller);
  GCleanUninstallConfirmed := False;
  Result := True;
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  AppDir, OldDir, OldVersion, OldUninstaller, Reason: string;
begin
  Result := True;
  if (not WizardSilent) and (CurPageID = wpReady) then
  begin
    GCleanUninstallConfirmed := False;
    AppDir := ExpandConstant('{app}');
    if ReadExistingInstallInfo(OldDir, OldVersion, OldUninstaller) then
    begin
      if NeedsCleanUninstall(OldDir, OldVersion, AppDir, '{#MyAppVersion}', Reason) then
      begin
        if not PromptCleanUninstall(OldDir, AppDir, Reason) then
        begin
          Result := False;
          Exit;
        end;
        GCleanUninstallConfirmed := True;
      end;
    end;
  end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  AppDir, OldDir, OldVersion, OldUninstaller, Reason: string;
begin
  Result := '';
  AppDir := ExpandConstant('{app}');

  if ReadExistingInstallInfo(OldDir, OldVersion, OldUninstaller) then
  begin
    if NeedsCleanUninstall(OldDir, OldVersion, AppDir, '{#MyAppVersion}', Reason) then
    begin
      if (not WizardSilent) and (not GCleanUninstallConfirmed) then
      begin
        if not PromptCleanUninstall(OldDir, AppDir, Reason) then
        begin
          Result := '您已取消卸载旧版，安装已中止，现有软件未作任何更改。';
          Exit;
        end;
      end;
      if not RunOldUninstaller(OldDir, OldUninstaller, WizardSilent) then
      begin
        Result := '未能完成旧版 Xin GameMate 的卸载（可能仍有游戏占用覆盖层组件或进程未退出），安装已中止。';
        Exit;
      end;
    end;
  end;

  if not GracefullyCloseHost(AppDir, WizardSilent) then
  begin
    Result := '未能关闭正在运行的 Xin GameMate，安装已取消。请退出软件后重试。';
    Exit;
  end;
  if not EnsureFilesUnlocked(AppDir, WizardSilent) then
  begin
    Result := '检测到仍有正在运行的游戏占用 XinGameMate.Overlay.dll / XinGameMate.Overlay.x86.dll，安装已取消。请先关闭游戏后重试。';
    Exit;
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  AppDir, Params: string;
  ResultCode: Integer;
begin
  if CurStep = ssPostInstall then
  begin
    // Grant read+execute only to AppContainer/LPAC SIDs on the binary install folder
    // (never user data) so Chromium sandboxed utility processes do not hit 0x5 on %LOCALAPPDATA%\Programs.
    AppDir := RemoveBackslashUnlessRoot(ExpandConstant('{app}'));
    if (Length(AppDir) > 3) and DirExists(AppDir) then
    begin
      Params := '"' + AppDir + '" /grant "*S-1-15-2-1:(OI)(CI)(RX)" /grant "*S-1-15-2-2:(OI)(CI)(RX)" /T /C /Q';
      Exec(ExpandConstant('{sys}\icacls.exe'), Params, '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
    end;
  end;
end;

function InitializeUninstall(): Boolean;
var
  AppDir: string;
begin
  GPurgeUserData := HasCmdSwitch('/PURGEDATA');
  GetCmdSwitchValue('/DATADIR=', GCustomDataDir);
  GNoRegistryCleanup := HasCmdSwitch('/NOREGISTRY');
  AppDir := ExpandConstant('{app}');
  if not GracefullyCloseHost(AppDir, UninstallSilent) then
  begin
    Result := False;
    Exit;
  end;
  if not EnsureFilesUnlocked(AppDir, UninstallSilent) then
  begin
    Result := False;
    Exit;
  end;
  Result := True;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  DataDir, AppExe, Params: string;
  ResultCode: Integer;
begin
  if CurUninstallStep = usUninstall then
  begin
    DataDir := EffectiveDataDir();
    if not UninstallSilent then
    begin
      if DirExists(DataDir) then
      begin
        GPurgeUserData := MsgBox(
          '是否同时彻底清空本机用户资料目录？' + #13#10#13#10 +
          DataDir + #13#10#13#10 +
          '包含：游戏库、待办事项、备忘录、攻略标签页、AI 对话与截图附件、模型 API 密钥及内置网页登录态。' + #13#10 +
          '绝不会影响任何游戏安装文件或游戏存档。' + #13#10#13#10 +
          '选择「否」（默认推荐）：保留全部用户资料，重装后自动恢复。' + #13#10 +
          '选择「是」：永久删除上述全部用户资料。',
          mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES;
      end;
    end;

    // Always clean up dangling Vulkan LoaderSettings references BEFORE uninstall deletes XinGameMate.Vulkan.json.
    AppExe := ExpandConstant('{app}\XinGameMate.exe');
    if FileExists(AppExe) then
    begin
      Params := '--gamemate-cleanup-vulkan --gamemate-data-dir="' + DataDir + '"';
      if GPurgeUserData then Params := Params + ' --gamemate-purge-data';
      if GNoRegistryCleanup then Params := Params + ' --gamemate-no-registry';
      Exec(AppExe, Params, '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
    end;
  end
  else if CurUninstallStep = usPostUninstall then
  begin
    DataDir := EffectiveDataDir();
    if GPurgeUserData and (Length(DataDir) > 4) and DirExists(DataDir) then
    begin
      DelTree(DataDir, True, True, True);
    end;
  end;
end;
