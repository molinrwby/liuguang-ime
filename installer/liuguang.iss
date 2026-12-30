; 流光蓝紫 (LiuguangIME) Inno Setup 6 安装脚本
#define MyAppName      "流光蓝紫 (LiuguangIME)"
#define MyAppShortName "流光蓝紫"
#define MyAppVersion   "0.1.1"
#define MyAppPublisher "molinrwby"
#define MyAppURL       "https://github.com/molinrwby/liuguang-ime"
#define MyAppExeName   "liuguang_server.exe"

[Setup]
AppId={{9B8C2F40-41F5-4D17-9A1E-7C3F6D2B81FF}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}/issues
AppUpdatesURL={#MyAppURL}/releases
DefaultDirName={autopf}\LiuguangIME
DisableDirPage=no
DefaultGroupName={#MyAppShortName}
AllowNoIcons=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
OutputDir=output
OutputBaseFilename=LiuguangIME-v{#MyAppVersion}-Setup
UninstallDisplayName={#MyAppName}
UninstallDisplayIcon={app}\{#MyAppExeName}
CloseApplications=no

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Messages]
SetupWindowTitle=安装 - {#MyAppName}
WizardSelectDir=选择安装位置
SelectDirDesc=您想将 {#MyAppShortName} 安装到哪里？
SelectDirLabel3=安装程序将把 {#MyAppShortName} 安装到以下文件夹中。
SelectDirBrowseLabel=点击“浏览”可自行选择其他安装目录，安装完成后即可删除安装包。
WizardSelectTasks=选择附加任务
SelectTasksDesc=您希望安装程序执行哪些附加操作？
SelectTasksLabel2=请选择安装 {#MyAppShortName} 时要执行的附加任务：
WizardReady=准备安装
ReadyLabel1=安装程序已准备好将 {#MyAppShortName} 安装到您的电脑中。
ReadyLabel2a=点击“安装”开始安装，或点击“上一步”更改设置。
FinishedHeadingLabel={#MyAppShortName} 已成功安装
FinishedLabelNoIcons=按 Win + 空格 即可切换到「流光蓝紫」输入法。安装完成后可以直接删除本安装包。
FinishedLabel=按 Win + 空格 即可切换到「流光蓝紫」输入法。安装完成后可以直接删除本安装包。
ButtonBack=< 上一步
ButtonNext=下一步 >
ButtonInstall=安装
ButtonFinish=完成
ButtonCancel=取消
ButtonBrowse=浏览...

[Tasks]
Name: "autostart"; Description: "开机自动启动流光蓝紫后台服务（推荐，重启电脑直接可用）"; Flags: checkedonce

[Files]
Source: "payload\liuguang_server.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "payload\liuguang_tsf.dll"; DestDir: "{app}"; Flags: ignoreversion restartreplace uninsrestartdelete
Source: "payload\rime.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "payload\config\*"; DestDir: "{app}\config"; Flags: ignoreversion recursesubdirs createallsubdirs onlyifdoesntexist
Source: "payload\rime_ice\*"; DestDir: "{app}\rime_ice"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "payload\使用说明.txt"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\启动流光蓝紫后台服务"; Filename: "{app}\{#MyAppExeName}"
Name: "{group}\打开流光蓝紫测试窗"; Filename: "{app}\{#MyAppExeName}"; Parameters: "--demo"
Name: "{group}\打开配置文件"; Filename: "{app}\config\default_config.json"
Name: "{group}\卸载流光蓝紫"; Filename: "{uninstallexe}"

[Registry]
Root: HKLM; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "LiuguangIME"; ValueData: """{app}\{#MyAppExeName}"""; Flags: uninsdeletevalue; Tasks: autostart

[Code]
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  ResultCode: Integer;
begin
  Exec('taskkill.exe', '/F /IM liuguang_server.exe', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Sleep(250);
  Result := '';
end;

[Run]
Filename: "icacls.exe"; Parameters: """{app}"" /grant ""*S-1-15-2-1:(OI)(CI)(RX)"" /T /Q"; Flags: runhidden waituntilterminated
Filename: "{sys}\regsvr32.exe"; Parameters: "/s ""{app}\liuguang_tsf.dll"""; Flags: runhidden waituntilterminated
Filename: "{app}\{#MyAppExeName}"; Description: "立即启动流光蓝紫输入法"; Flags: nowait postinstall runasoriginaluser skipifsilent

[UninstallRun]
Filename: "taskkill.exe"; Parameters: "/F /IM liuguang_server.exe"; Flags: runhidden; RunOnceId: "KillLiuguang"
Filename: "{sys}\regsvr32.exe"; Parameters: "/u /s ""{app}\liuguang_tsf.dll"""; Flags: runhidden waituntilterminated; RunOnceId: "UnregLiuguangTsf"