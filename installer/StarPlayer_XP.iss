; ============================================================================
;  StarPlayer Windows XP SP3 Installer (Inno Setup 5)  -  v3.5.0 (20261230)
; ============================================================================
;  Compatible with Windows XP SP3, Vista, 7, 8, 10, 11 (x86 subsystem 5.01).
;  Build with Inno Setup 5 ISCC:
;    "C:\Windows.old\Program Files (x86)\Inno Setup 5\ISCC.exe" installer\StarPlayer_XP.iss
; ============================================================================

#define MyAppName "StarPlayer (Windows XP)"
#define MyAppShortName "StarPlayer"
#define MyAppVersion "3.5.0"
#define MyAppBuild "20261230"
#define MyAppPublisher "StarPlayer Project"
#define MyAppURL "https://gitlab.com/ibay770/starplayer"
#define MyAppExe "StarPlayer_XP.exe"

[Setup]
AppId={{8E4F21A6-93C2-4B7D-AD51-2F8E6C0B7A44}
AppName={#MyAppName}
AppVersion={#MyAppVersion}.{#MyAppBuild}
AppVerName={#MyAppShortName} v{#MyAppVersion} Windows XP SP3 (Build {#MyAppBuild})
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}
DefaultDirName={pf}\{#MyAppShortName}
DefaultGroupName={#MyAppName}
UninstallDisplayIcon={app}\{#MyAppExe}
ChangesAssociations=yes
MinVersion=0,5.01sp3
OutputDir=..\dist
OutputBaseFilename=StarPlayer_v{#MyAppVersion}_WinXP_Setup
Compression=lzma2/max
SolidCompression=yes
PrivilegesRequired=admin

[Tasks]
Name: "desktopicon"; Description: "Create a &desktop icon"; GroupDescription: "Additional icons:"
Name: "quicklaunchicon"; Description: "Create &Quick Launch icon"; GroupDescription: "Additional icons:"; Flags: unchecked
Name: "clialias"; Description: "Register '&starplayer' command alias (Win+R && Command Prompt)"; GroupDescription: "Command aliases & Windows Media Player replacement:"
Name: "wmplayeralias"; Description: "Replace Windows Media Player: Register '&wmplayer' alias && redirect wmplayer.exe to StarPlayer (reversible)"; GroupDescription: "Command aliases & Windows Media Player replacement:"; Flags: unchecked

[Files]
Source: "..\build_xp\StarPlayer_XP.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\src\starplayer.ico"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\deps\ffmpeg_x86\bin\avcodec-lav-63.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\deps\ffmpeg_x86\bin\avformat-lav-63.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\deps\ffmpeg_x86\bin\avutil-lav-61.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\deps\ffmpeg_x86\bin\swresample-lav-7.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\deps\ffmpeg_x86\bin\swscale-lav-10.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\deps\ffmpeg_x86\bin\avfilter-lav-12.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\deps\ffmpeg\LICENSE.txt"; DestDir: "{app}"; Flags: ignoreversion
; --- Brotli decoder for WOFF2 fonts (dynamically loaded by WicFont; MIT) ---
Source: "..\deps\brotli_x86\bin\brotlidec.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\deps\brotli_x86\LICENSE"; DestDir: "{app}"; DestName: "LICENSE-brotli.txt"; Flags: ignoreversion

[Icons]
Name: "{group}\{#MyAppName}"; Filename: "{app}\{#MyAppExe}"
Name: "{group}\Uninstall {#MyAppName}"; Filename: "{uninstallexe}"
Name: "{commondesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExe}"; Tasks: desktopicon
Name: "{userappdata}\Microsoft\Internet Explorer\Quick Launch\{#MyAppName}"; Filename: "{app}\{#MyAppExe}"; Tasks: quicklaunchicon

[Registry]
Root: HKLM; Subkey: "SOFTWARE\Classes\StarPlayer.MediaFile"; ValueType: string; ValueData: "StarPlayer Media File"; Flags: uninsdeletekey
Root: HKLM; Subkey: "SOFTWARE\Classes\StarPlayer.MediaFile\DefaultIcon"; ValueType: string; ValueData: "{app}\{#MyAppExe},0"; Flags: uninsdeletekey
Root: HKLM; Subkey: "SOFTWARE\Classes\StarPlayer.MediaFile\shell\open\command"; ValueType: string; ValueData: """{app}\{#MyAppExe}"" ""%1"""; Flags: uninsdeletekey
Root: HKLM; Subkey: "SOFTWARE\Classes\SystemFileAssociations\video\shell\StarPlayer.Play"; ValueType: string; ValueData: "Play with StarPlayer"; Flags: uninsdeletekey
Root: HKLM; Subkey: "SOFTWARE\Classes\SystemFileAssociations\video\shell\StarPlayer.Play\command"; ValueType: string; ValueData: """{app}\{#MyAppExe}"" ""%1"""
Root: HKLM; Subkey: "SOFTWARE\Classes\SystemFileAssociations\audio\shell\StarPlayer.Play"; ValueType: string; ValueData: "Play with StarPlayer"; Flags: uninsdeletekey
Root: HKLM; Subkey: "SOFTWARE\Classes\SystemFileAssociations\audio\shell\StarPlayer.Play\command"; ValueType: string; ValueData: """{app}\{#MyAppExe}"" ""%1"""

[Run]
Filename: "{app}\{#MyAppExe}"; Parameters: "--register-alias"; Flags: runhidden; Tasks: clialias
Filename: "{app}\{#MyAppExe}"; Parameters: "--register-wmplayer"; Flags: runhidden; Tasks: wmplayeralias
Filename: "{app}\{#MyAppExe}"; Description: "{cm:LaunchProgram,{#MyAppName}}"; Flags: nowait postinstall skipifsilent

[UninstallRun]
Filename: "{app}\{#MyAppExe}"; Parameters: "--unregister-wmplayer"; Flags: runhidden
Filename: "{app}\{#MyAppExe}"; Parameters: "--uninstall-codecs"; Flags: runhidden
