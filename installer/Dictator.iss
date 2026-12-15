; Чистый установщик Dictator. Личные данные, ключи, OAuth-токены,
; подписки и сессии в пакет не включаются.
#define MyAppName "Dictator"
#ifndef MyAppVersion
  #define MyAppVersion "0.1.6"
#endif
#define MyAppPublisher "Dictator Project"
#define MyAppExeName "Dictator.exe"

[Setup]
AppId={{B7A3E3B2-6C2A-4C9E-9F5B-6D0C1A7E4D21}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppPublisher}
DefaultDirName={localappdata}\Programs\{#MyAppName}
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
OutputDir=Output
#ifdef Offline
OutputBaseFilename=Dictator-Setup-{#MyAppVersion}-Offline
#else
OutputBaseFilename=Dictator-Setup-{#MyAppVersion}
#endif
SetupIconFile=..\icon.ico
UninstallDisplayIcon={app}\{#MyAppExeName}
UninstallDisplayName={#MyAppName} {#MyAppVersion}
VersionInfoVersion={#MyAppVersion}.0
VersionInfoProductTextVersion={#MyAppVersion}
VersionInfoTextVersion={#MyAppVersion}
Compression=lzma2/fast
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
CloseApplications=yes
CloseApplicationsFilter=*.exe,*.dll
RestartApplications=no
SetupLogging=yes

[Languages]
Name: "russian"; MessagesFile: "compiler:Languages\Russian.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#WebRuntime}"; DestDir: "{tmp}"; DestName: "WebRuntime.exe"; Flags: dontcopy nocompression
Source: "staging\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#MyAppExeName}"; Flags: nowait skipifnotsilent; Check: IsDictatorUpdate
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
Type: filesandordirs; Name: "{app}\opencode\data"
Type: filesandordirs; Name: "{app}\opencode\logs"
Type: filesandordirs; Name: "{app}\opencode\runtime"
Type: filesandordirs; Name: "{app}\antigravity\data"
Type: filesandordirs; Name: "{app}\antigravity\logs"

[CustomMessages]
russian.WebView2Missing=Для работы Dictator нужен Microsoft Edge WebView2 Runtime. Установить его сейчас?
english.WebView2Missing=Dictator requires Microsoft Edge WebView2 Runtime. Install it now?
russian.WebView2Failed=Не удалось установить WebView2 Runtime. Установите его вручную: https://go.microsoft.com/fwlink/p/?LinkId=2124703
english.WebView2Failed=Failed to install WebView2 Runtime. Install it manually: https://go.microsoft.com/fwlink/p/?LinkId=2124703
russian.RemoveUserData=Удалить личные данные Dictator (чаты, API-ключи, входы в подписки, сессии OpenCode/Antigravity) из папки %APPDATA%\Dictator?
english.RemoveUserData=Delete Dictator personal data (chats, API keys, subscription sign-ins, OpenCode/Antigravity sessions) from %APPDATA%\Dictator?

[Code]
function IsDictatorUpdate(): Boolean;
begin
  Result := ExpandConstant('{param:DICTATORUPDATE|0}') = '1';
end;

const
  WebView2ClientKey = 'Software\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}';

function WebView2RuntimeInstalled(): Boolean;
var
  Version: String;
begin
  Version := '';
  Result :=
    (RegQueryStringValue(HKLM64, WebView2ClientKey, 'pv', Version) and (Version <> '') and (Version <> '0.0.0.0')) or
    (RegQueryStringValue(HKLM32, WebView2ClientKey, 'pv', Version) and (Version <> '') and (Version <> '0.0.0.0')) or
    (RegQueryStringValue(HKCU64, WebView2ClientKey, 'pv', Version) and (Version <> '') and (Version <> '0.0.0.0')) or
    (RegQueryStringValue(HKCU32, WebView2ClientKey, 'pv', Version) and (Version <> '') and (Version <> '0.0.0.0'));
end;

function InstallWebView2Runtime(): Boolean;
var
  Bootstrapper: String;
  ResultCode: Integer;
begin
  Result := False;
  try
    ExtractTemporaryFile('WebRuntime.exe');
    Bootstrapper := ExpandConstant('{tmp}\WebRuntime.exe');
    if CompareText(GetSHA256OfFile(Bootstrapper), '{#WebHash}') <> 0 then Exit;
    Result := Exec(Bootstrapper, '/silent /install', '',
      SW_SHOW, ewWaitUntilTerminated, ResultCode) and
      (ResultCode = 0) and WebView2RuntimeInstalled();
  except
    Result := False;
  end;
end;

function InitializeSetup(): Boolean;
begin
  Result := True;
  if WebView2RuntimeInstalled() then
    Exit;

  if not WizardSilent then
  begin
    if MsgBox(ExpandConstant('{cm:WebView2Missing}'), mbConfirmation, MB_YESNO) <> IDYES then
    begin
      Result := False;
      Exit;
    end;
  end;

  if not InstallWebView2Runtime() then
  begin
    if not WizardSilent then
      MsgBox(ExpandConstant('{cm:WebView2Failed}'), mbError, MB_OK);
    Result := False;
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usPostUninstall then
  begin
    if (not UninstallSilent) and
       (MsgBox(ExpandConstant('{cm:RemoveUserData}'), mbConfirmation, MB_YESNO) = IDYES) then
      DelTree(ExpandConstant('{userappdata}\Dictator'), True, True, True);
  end;
end;
