; WindowsTaskbarLyrics Inno Setup installer
; 编译前建议将官方 vc_redist.x64.exe 放到 installer\prereq\。
; 如果该文件不存在，脚本仍可编译，但生成的安装包要求目标系统已有
; Visual C++ x64 Redistributable；正式发布前应补齐该前置依赖。

#if Ver < 0x06060000
#error "Inno Setup 6.6.0 or later is required for system light/dark mode support."
#endif

#ifndef AppVersion
#define AppVersion "3.4.0"
#endif
#ifndef AppVersionNumeric
#define AppVersionNumeric AppVersion + ".0"
#endif
#ifndef ChineseMessagesFile
#define ChineseMessagesFile "compiler:Languages\ChineseSimplified.isl"
#endif
#ifndef BuildDir
#define BuildDir "..\dist\package"
#endif
#define BuildDirPath AddBackslash(SourcePath) + BuildDir
#define BuildExe BuildDirPath + "\WindowsTaskbarLyrics.exe"
#define BundledKugouPlugin BuildDirPath + "\plugins\kugou-timeline.exe"

#ifnexist "prereq\vc_redist.x64.exe"
#warning "Missing installer\prereq\vc_redist.x64.exe; the generated installer will not install the MSVC runtime."
#endif

#if FileExists(BuildExe) == 0
#error "Staged Release executable not found; run cmake --install before packaging."
#endif

; Compile-time guard: --verify-release returns 0 only for a Release build.
#if Exec(BuildExe, "--verify-release", BuildDirPath, 1, 0) != 0
#error "Staged WindowsTaskbarLyrics.exe is not a Release build."
#endif

[Setup]
; AppId 是 Inno Setup 的升级身份，沿用旧值以确保旧版本可被覆盖升级。
AppId=QQMusicLyric
AppName=Windows 任务栏歌词
AppVersion={#AppVersion}
AppPublisher=H0308
AppPublisherURL=https://github.com/ybhgl/taskbar-lyrics-displayer
DefaultDirName={autopf}\WindowsTaskbarLyrics
DefaultGroupName=Windows 任务栏歌词
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
OutputDir=..\dist
OutputBaseFilename=WindowsTaskbarLyrics-{#AppVersion}-Setup
SetupIconFile=..\asset\logo-dark.ico
UninstallDisplayIcon={app}\WindowsTaskbarLyrics.exe
UninstallDisplayName=Windows 任务栏歌词
; 默认不自动关闭正在运行的程序；软件内更新会通过 /CLOSEAPPLICATIONS 显式覆盖。
CloseApplications=no
Compression=lzma2
SolidCompression=yes
WizardStyle=modern dynamic
VersionInfoVersion={#AppVersionNumeric}
VersionInfoCompany=H0308
VersionInfoDescription=Windows 任务栏歌词安装程序
VersionInfoProductName=Windows Taskbar Lyrics
; 附加任务每次都默认不勾选，不沿用上次安装的选择。
UsePreviousTasks=no
; 酷狗插件待安装标记写入当前用户注册表，由程序启动时在用户配置目录完成安装。
UsedUserAreasWarning=no

[Languages]
Name: "chinesesimplified"; MessagesFile: "{#ChineseMessagesFile}"

#if FileExists(BundledKugouPlugin)
[Tasks]
Name: "kugouplugin"; Description: "安装酷狗音乐进度插件（软件启动时安装到当前 Windows 用户的配置目录，已安装时更新为新版）"; GroupDescription: "播放器插件:"; Flags: unchecked

[Registry]
Root: HKCU; Subkey: "Software\QQMusicLyric"; ValueType: dword; ValueName: "PendingKugouTimelinePluginInstall"; ValueData: "1"; Flags: uninsdeletevalue; Tasks: kugouplugin
#endif

[Files]
Source: "{#BuildDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

#ifexist "prereq\vc_redist.x64.exe"
Source: "prereq\vc_redist.x64.exe"; DestDir: "{tmp}"; Flags: deleteafterinstall
#endif

[Icons]
Name: "{autoprograms}\Windows 任务栏歌词"; Filename: "{app}\WindowsTaskbarLyrics.exe"; WorkingDir: "{app}"; AppUserModelID: "H0308.WindowsTaskbarLyrics"

[Run]
#ifexist "prereq\vc_redist.x64.exe"
Filename: "{tmp}\vc_redist.x64.exe"; Parameters: "/install /quiet /norestart"; StatusMsg: "正在安装 Microsoft Visual C++ 运行库..."; Flags: waituntilterminated; Check: VcRedistNeeded
#endif
Filename: "{app}\WindowsTaskbarLyrics.exe"; Description: "启动 Windows 任务栏歌词"; Flags: nowait postinstall skipifsilent

[Code]
const
  AutoStartKey = 'Software\Microsoft\Windows\CurrentVersion\Run';
  AutoStartValue = 'QQMusicLyric';
  AppExeName = 'WindowsTaskbarLyrics.exe';
  VcRuntimeKey = 'SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64';

var
  VcRedistSkippedVersion: String;

{ 通过 WMI 按可执行文件名精确枚举进程；WMI 不可用时返回 False 以免误拦截安装。 }
function IsAppRunning: Boolean;
var
  WbemLocator: Variant;
  WbemServices: Variant;
  Processes: Variant;
begin
  Result := False;
  try
    WbemLocator := CreateOleObject('WbemScripting.SWbemLocator');
    WbemServices := WbemLocator.ConnectServer('.', 'root\CIMV2');
    Processes := WbemServices.ExecQuery(
      'SELECT ProcessId FROM Win32_Process WHERE Name = ''' + AppExeName +
      ''' OR Name = ''QQMusicLyric.exe''');
    Result := Processes.Count > 0;
  except
    Result := False;
  end;
end;

{ 软件内更新由 C++ 传入 Inno Setup 官方 /CLOSEAPPLICATIONS 参数。
  外部直接运行安装包不带该参数，继续走手动退出流程。 }
function IsInAppUpdate: Boolean;
var
  I: Integer;
begin
  Result := False;
  for I := 1 to ParamCount do
  begin
    if CompareText(ParamStr(I), '/CLOSEAPPLICATIONS') = 0 then
    begin
      Result := True;
      exit;
    end;
  end;
end;

{ 外部安装包启动前拦截：进程仍在运行时提示用户先手动退出，可重试或取消安装。 }
function InitializeSetup: Boolean;
begin
  Result := True;
  if IsInAppUpdate then
    exit;

  while IsAppRunning do
  begin
    if MsgBox('检测到 Windows 任务栏歌词正在运行。' + #13#10 + #13#10 +
      '请先在系统托盘图标上右键退出软件，然后点击“重试”继续安装；' +
      '点击“取消”将退出安装程序。',
      mbError, MB_RETRYCANCEL) = IDCANCEL then
    begin
      Result := False;
      exit;
    end;
  end;
end;

{ 外部安装包点击“安装”后再次确认：覆盖向导停留期间用户重新打开软件的情况。 }
function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';
  if IsInAppUpdate then
    exit;

  while IsAppRunning do
  begin
    if MsgBox('检测到 Windows 任务栏歌词正在运行。' + #13#10 + #13#10 +
      '请先在系统托盘图标上右键退出软件，然后点击“重试”继续安装；' +
      '点击“取消”将退出安装程序。',
      mbError, MB_RETRYCANCEL) = IDCANCEL then
    begin
      Result := '安装已取消：Windows 任务栏歌词正在运行。';
      exit;
    end;
  end;
end;

procedure MigrateAutoStartPath;
var
  ExistingCommand: String;
  NewCommand: String;
begin
  { 只迁移已经存在的自启动值，不把未启用自启动的用户改成启用。 }
  if not RegQueryStringValue(HKEY_CURRENT_USER, AutoStartKey, AutoStartValue,
    ExistingCommand) then
    exit;

  { 当前程序写入的值就是带引号的 exe 路径；安装后改成新安装目录。 }
  NewCommand := '"' + ExpandConstant('{app}\WindowsTaskbarLyrics.exe') + '"';
  RegWriteStringValue(HKEY_CURRENT_USER, AutoStartKey, AutoStartValue, NewCommand);
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then
    MigrateAutoStartPath;
end;

{ 按主版本、次版本、生成号、修订号依次比较，返回 A 是否不低于 B。 }
function VersionAtLeast(AMajor, AMinor, ABld, ARbld, BMajor, BMinor, BBld, BRbld: Cardinal): Boolean;
begin
  if AMajor <> BMajor then
    Result := AMajor > BMajor
  else if AMinor <> BMinor then
    Result := AMinor > BMinor
  else if ABld <> BBld then
    Result := ABld > BBld
  else
    Result := ARbld >= BRbld;
end;

{ 系统已有不低于附带版本的 VC++ x64 运行库时跳过安装；无法读取任一版本时照常安装。 }
function VcRedistNeeded: Boolean;
var
  Installed, Major, Minor, Bld, Rbld: Cardinal;
  BundledMS, BundledLS: Cardinal;
begin
  Result := True;
  if not RegQueryDWordValue(HKLM64, VcRuntimeKey, 'Installed', Installed) or (Installed <> 1) then
    exit;
  if not RegQueryDWordValue(HKLM64, VcRuntimeKey, 'Major', Major) or
     not RegQueryDWordValue(HKLM64, VcRuntimeKey, 'Minor', Minor) or
     not RegQueryDWordValue(HKLM64, VcRuntimeKey, 'Bld', Bld) then
    exit;
  if not RegQueryDWordValue(HKLM64, VcRuntimeKey, 'Rbld', Rbld) then
    Rbld := 0;
  if not GetVersionNumbers(ExpandConstant('{tmp}\vc_redist.x64.exe'), BundledMS, BundledLS) then
    exit;
  if not VersionAtLeast(Major, Minor, Bld, Rbld,
                        BundledMS shr 16, BundledMS and $FFFF,
                        BundledLS shr 16, BundledLS and $FFFF) then
    exit;

  Result := False;
  VcRedistSkippedVersion := IntToStr(Major) + '.' + IntToStr(Minor) + '.' + IntToStr(Bld);
  WizardForm.StatusLabel.Caption :=
    '已检测到 Microsoft Visual C++ 运行库 ' + VcRedistSkippedVersion + '，自动跳过安装';
end;

{ 结束页补充运行库跳过说明，并按新增的文字高度下移“启动程序”勾选项。 }
procedure CurPageChanged(CurPageID: Integer);
var
  Delta: Integer;
begin
  if (CurPageID <> wpFinished) or (VcRedistSkippedVersion = '') then
    exit;
  WizardForm.FinishedLabel.Caption := WizardForm.FinishedLabel.Caption + #13#10 + #13#10 +
    '系统中已安装 Microsoft Visual C++ 运行库 ' + VcRedistSkippedVersion +
    '，不低于本安装包附带的版本，已自动跳过运行库安装。';
  Delta := WizardForm.AdjustLabelHeight(WizardForm.FinishedLabel);
  WizardForm.RunList.Top := WizardForm.RunList.Top + Delta;
end;
