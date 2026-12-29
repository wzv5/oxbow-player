; Oxbow Player Windows installer (N210).
; Version, staging and output paths are injected on the ISCC command line:
;   ISCC /DMyAppVersion=<ver> /DStageDir=<abs> /DOutputDir=<abs> [/DSetupBaseName=<name>]
; Only directives and parameters shared by Inno Setup 6.3+ and 7.x are used:
; CI compiles with 6.x, local verification compiles with both; 7-only items
; (e.g. SetupArchitecture) must not appear here or 6.x fails to compile.
; This file is UTF-8 with BOM: ISCC only reads BOM-less files as ANSI.

#ifndef MyAppVersion
  #error MyAppVersion is required: /DMyAppVersion=<version>
#endif
#ifndef StageDir
  #error StageDir is required: /DStageDir=<absolute path of the installer staging root>
#endif
#ifndef OutputDir
  #define OutputDir "."
#endif
#ifndef SetupBaseName
  #define SetupBaseName "oxbow-windows-x64-setup"
#endif

#define MyAppId "{{459C427B-A6B4-4E1B-8225-C715EA4D2469}"
#define MyAppName "Oxbow Player"

[Setup]
AppId={#MyAppId}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppName}
DefaultDirName={autopf}\{#MyAppName}
; 只保留全局安装：启动即 UAC，故不设 PrivilegesRequiredOverridesAllowed
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
UninstallDisplayIcon={app}\oxbow.exe
SetupIconFile=..\icon\oxbow.ico
OutputDir={#OutputDir}
OutputBaseFilename={#SetupBaseName}
DisableProgramGroupPage=yes
CloseApplications=yes

[Tasks]
Name: "assoc"; Description: "{cm:AssocTask}"

[Files]
Source: "{#StageDir}\oxbow.exe"; DestDir: "{app}"
Source: "{#StageDir}\oxbow.com"; DestDir: "{app}"
Source: "{#StageDir}\oxbowcore.dll"; DestDir: "{app}"
Source: "{#StageDir}\MediaInfo.dll"; DestDir: "{app}"
Source: "{#StageDir}\libmpv-2.dll"; DestDir: "{app}"
Source: "{#StageDir}\libbluray-*.jar"; DestDir: "{app}"
Source: "{#StageDir}\oxbowiconlib.dll"; DestDir: "{app}"
Source: "{#StageDir}\oxbow-register.bat"; DestDir: "{app}"
Source: "{#StageDir}\oxbow-unregister.bat"; DestDir: "{app}"

[Icons]
; AppUserModelID 与 src/core_shim_common.h 的 App::Common::kAppUserModelId 同值，两处同改
Name: "{commonprograms}\{#MyAppName}"; Filename: "{app}\oxbow.exe"; AppUserModelID: "io.github.wzv5.oxbow-player"

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "chinesesimplified"; MessagesFile: "ChineseSimplified.isl"

[CustomMessages]
english.AssocTask=Associate media files
english.RegisterFailed=Registering file associations failed (exit code %1). The installation is complete; run oxbow-register.bat in the installation folder to retry.
english.Occupied=Oxbow Player is running: oxbowcore.dll is in use. Close Oxbow Player, then run the uninstaller again.
english.DeleteConfig=Delete user configuration?
chinesesimplified.AssocTask=关联媒体文件
chinesesimplified.RegisterFailed=注册文件关联失败（退出码 %1）。安装已完成，可稍后运行安装目录里的 oxbow-register.bat 重试。
chinesesimplified.Occupied=Oxbow Player 正在运行：oxbowcore.dll 被占用。请关闭 Oxbow Player，然后重新运行卸载程序。
chinesesimplified.DeleteConfig=是否删除用户配置？

[Code]
const
  ACCESS_DELETE = $00010000;
  FILE_SHARE_ALL = 7;  // READ | WRITE | DELETE
  OPEN_EXISTING = 3;
  ERROR_FILE_NOT_FOUND = 2;
  ERROR_PATH_NOT_FOUND = 3;

function CreateFileW(lpFileName: String; dwDesiredAccess: DWORD;
  dwShareMode: DWORD; lpSecurityAttributes: Longint;
  dwCreationDisposition: DWORD; dwFlagsAndAttributes: DWORD;
  hTemplateFile: Longint): Longint;
  external 'CreateFileW@kernel32.dll stdcall';

procedure CloseHandle(hObject: Longint);
  external 'CloseHandle@kernel32.dll stdcall';

function KernelGetLastError: DWORD;
  external 'GetLastError@kernel32.dll stdcall';

// 探测核心 DLL 是否可删
function OxbowCoreInUse(const Path: String): Boolean;
var
  Handle: Longint;
  LastError: DWORD;
begin
  Handle := CreateFileW(Path, ACCESS_DELETE, FILE_SHARE_ALL,
                        0, OPEN_EXISTING, 0, 0);
  if Handle <> -1 then
  begin
    CloseHandle(Handle);
    Result := False;
    Exit;
  end;
  LastError := KernelGetLastError;
  Result := (LastError <> ERROR_FILE_NOT_FOUND) and
            (LastError <> ERROR_PATH_NOT_FOUND);
end;

// 升级时跳过任务页：勾选状态由 UsePreviousTasks 沿用，且安装侧未勾选只跳过 --register，不反注册
// 依赖 UsePreviousAppDir 保持 yes；判据与 UsePreviousTasks 的“同应用”检测同源
function ShouldSkipPage(PageID: Integer): Boolean;
begin
  Result := (PageID = wpSelectTasks) and (WizardForm.PrevAppDir <> '');
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  ResultCode: Integer;
begin
  if CurStep <> ssPostInstall then
    Exit;
  if not WizardIsTaskSelected('assoc') then
    Exit;
  if (not Exec(ExpandConstant('{app}\oxbow.exe'), '--register', '',
               SW_HIDE, ewWaitUntilTerminated, ResultCode)) or
     (ResultCode <> 0) then
    MsgBox(FmtMessage(CustomMessage('RegisterFailed'), [IntToStr(ResultCode)]),
           mbError, MB_OK);
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  ResultCode: Integer;
  ConfigDir: String;
begin
  if CurUninstallStep <> usUninstall then
    Exit;

  // 1. 占用探测
  if OxbowCoreInUse(ExpandConstant('{app}\oxbowcore.dll')) then
  begin
    if not UninstallSilent then
      MsgBox(CustomMessage('Occupied'), mbError, MB_OK);
    Log('oxbowcore.dll is in use; uninstall aborted');
    Abort;
  end;

  // 2. 反注册
  Exec(ExpandConstant('{app}\oxbow.exe'), '--unregister', '',
       SW_HIDE, ewWaitUntilTerminated, ResultCode);

  // 3. 删配置目录
  //    静默卸载不问、按保留处理；默认键是「否」，明确选「是」才删
  ConfigDir := ExpandConstant('{localappdata}\oxbow-player');
  if DirExists(ConfigDir) and not UninstallSilent then
    if MsgBox(CustomMessage('DeleteConfig'), mbConfirmation,
              MB_YESNO or MB_DEFBUTTON2) = IDYES then
      DelTree(ConfigDir, True, True, True);
end;
