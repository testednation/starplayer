; ============================================================================
;  StarPlayer Inno Setup installer (32-bit x86)  –  v3.3.0 (Build 20261228)
; ============================================================================
;  Runs on both 32-bit (x86) and 64-bit Windows.
;  Bundles the 32-bit LAV FFmpeg runtime so no download prompt appears on
;  first run, registers the 32-bit Shell Extension, file associations, and
;  Windows AutoPlay handlers.
;  Build:  ISCC installer\StarPlayer_x86.iss     (output -> dist\)
; ============================================================================

#define MyAppName "StarPlayer (32-bit)"
#define MyAppShortName "StarPlayer"
#define MyAppVersion "3.3.0"
#define MyAppBuild "20261228"
#define MyAppPublisher "StarPlayer Project"
#define MyAppURL "https://gitlab.com/ibay770/starplayer"
#define MyAppExe "StarPlayer.exe"

[Setup]
AppId={{8E4F21A6-93C2-4B7D-AD51-2F8E6C0B7A43}
AppName={#MyAppName}
AppVersion={#MyAppVersion}.{#MyAppBuild}
AppVerName={#MyAppShortName} v{#MyAppVersion} x86 (Build {#MyAppBuild})
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}
DefaultDirName={autopf32}\{#MyAppShortName}
DefaultGroupName={#MyAppName}
UninstallDisplayIcon={app}\{#MyAppExe}
ChangesAssociations=yes
ArchitecturesAllowed=x86compatible
OutputDir=..\dist
OutputBaseFilename=StarPlayer_v{#MyAppVersion}_x86_Setup
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
PrivilegesRequired=admin
UsedUserAreasWarning=no
CloseApplications=force
RestartApplications=no

[Tasks]
Name: "desktopicon"; Description: "Create a &desktop icon"; GroupDescription: "Additional icons:"
Name: "quicklaunchicon"; Description: "Create &Quick Launch icon"; GroupDescription: "Additional icons:"; Flags: unchecked
Name: "thumbpreview"; Description: "Register Windows Explorer &Thumbnails, Icons && Preview Pane for ALL 112+ video, audio cover art, image && RAW codecs"; GroupDescription: "Windows Shell && Open With integration:"
Name: "shellnamespace"; Description: "Add 'StarPlayer' virtual folder to Windows Explorer (&This PC && Sidebar Shell Namespace)"; GroupDescription: "Windows Shell && Open With integration:"
Name: "clialias"; Description: "Register '&starplayer' command alias (Win+R, Command Prompt && PowerShell)"; GroupDescription: "Windows Shell && Open With integration:"
Name: "wmplayeralias"; Description: "Replace Windows Media Player: Register '&wmplayer' alias && redirect wmplayer.exe to StarPlayer (reversible)"; GroupDescription: "Windows Shell && Open With integration:"; Flags: unchecked
Name: "openwithmedia"; Description: "Register StarPlayer as a Media Player in Windows '&Open With' && Default Apps"; GroupDescription: "Windows Shell && Open With integration:"
Name: "wiccodecs"; Description: "Install Windows Imaging Component (&WIC) everything: decoder + encoder, 85+ formats incl. SVG/PDF/EPS rasterizer + EXIF/XMP/ICC metadata"; GroupDescription: "System-wide codecs (for other Windows apps):"
Name: "mftcodecs"; Description: "Replace Windows &Media Foundation: per-codec + generic decoders, encoders + container/scheme handlers (MKV/WebM/AVI/MOV/FLV/TS/HLS/DASH in MF apps)"; GroupDescription: "System-wide codecs (for other Windows apps):"
Name: "replacemf"; Description: "Star Only: back up && disable stock MF handlers so StarPlayer replaces Media Foundation (reversible, Restore Stock Codecs)"; GroupDescription: "System-wide codecs (for other Windows apps):"; Flags: unchecked
Name: "mfshim"; Description: "Install app-local Media Foundation shim pack (mfplat/mf/mfreadwrite for Windows N/LTSC/WinPE, copy beside apps - never System32)"; GroupDescription: "System-wide codecs (for other Windows apps):"; Flags: unchecked
Name: "ffmpegpath"; Description: "Expose StarPlayer FFmpeg shared libraries to System &PATH"; GroupDescription: "System-wide codecs (for other Windows apps):"; Flags: unchecked

[Files]
; --- 32-bit x86 Application ---
Source: "..\build32_ninja\StarPlayer.exe"; DestDir: "{app}"; Flags: ignoreversion uninsrestartdelete
Source: "..\build32_ninja\StarPlayerShellExt.dll"; DestDir: "{app}"; DestName: "StarPlayerShellExt.dll"; Flags: 32bit restartreplace uninsrestartdelete ignoreversion uninsremovereadonly
Source: "..\build32_ninja\StarPlayerSetup.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\src\starplayer.ico"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\build32_ninja\mfplat.dll"; DestDir: "{app}\mf-shim"; Flags: ignoreversion; Tasks: mfshim
Source: "..\build32_ninja\mf.dll"; DestDir: "{app}\mf-shim"; Flags: ignoreversion; Tasks: mfshim
Source: "..\build32_ninja\mfreadwrite.dll"; DestDir: "{app}\mf-shim"; Flags: ignoreversion; Tasks: mfshim
Source: "..\src\MfShim\README-MF-SHIM.md"; DestDir: "{app}\mf-shim"; Flags: ignoreversion; Tasks: mfshim
Source: "..\docs\SMOKE-TEST-v3.3.0.md"; DestDir: "{app}"; Flags: ignoreversion
; --- Bundled 32-bit FFmpeg runtime (LAVFilters x86 shared DLLs) ---
Source: "..\deps\ffmpeg_x86\bin\avcodec-63.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\deps\ffmpeg_x86\bin\avformat-63.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\deps\ffmpeg_x86\bin\avutil-61.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\deps\ffmpeg_x86\bin\swresample-7.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\deps\ffmpeg_x86\bin\swscale-10.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\deps\ffmpeg_x86\bin\avfilter-12.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\deps\ffmpeg\LICENSE.txt"; DestDir: "{app}"; Flags: ignoreversion
; --- Brotli decoder for WOFF2 fonts (dynamically loaded by WicFont; MIT) ---
Source: "..\deps\brotli_x86\bin\brotlidec.dll"; DestDir: "{app}"; Flags: 32bit ignoreversion
Source: "..\deps\brotli_x86\LICENSE"; DestDir: "{app}"; DestName: "LICENSE-brotli.txt"; Flags: ignoreversion

[Icons]
Name: "{group}\{#MyAppName}"; Filename: "{app}\{#MyAppExe}"
Name: "{group}\Uninstall {#MyAppName}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExe}"; Tasks: desktopicon
Name: "{userappdata}\Microsoft\Internet Explorer\Quick Launch\{#MyAppName}"; Filename: "{app}\{#MyAppExe}"; Tasks: quicklaunchicon

; ============================================================================
;  ProgID  (mirrors RegisterFileAssociations, machine-wide)
; ============================================================================
[Registry]
Root: HKLM; Subkey: "SOFTWARE\Classes\StarPlayer.MediaFile"; ValueType: string; ValueData: "StarPlayer Media File"; Flags: uninsdeletekey
Root: HKLM; Subkey: "SOFTWARE\Classes\StarPlayer.MediaFile\DefaultIcon"; ValueType: string; ValueData: "{app}\{#MyAppExe},0"; Flags: uninsdeletekey
Root: HKLM; Subkey: "SOFTWARE\Classes\StarPlayer.MediaFile\shell\open\command"; ValueType: string; ValueData: """{app}\{#MyAppExe}"" ""%1"""; Flags: uninsdeletekey

; --- "Play with StarPlayer" verbs (video / audio / folders) ---
Root: HKLM; Subkey: "SOFTWARE\Classes\SystemFileAssociations\video\shell\StarPlayer.Play"; ValueType: string; ValueData: "Play with StarPlayer"; Flags: uninsdeletekey
Root: HKLM; Subkey: "SOFTWARE\Classes\SystemFileAssociations\video\shell\StarPlayer.Play"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExe},0"
Root: HKLM; Subkey: "SOFTWARE\Classes\SystemFileAssociations\video\shell\StarPlayer.Play\command"; ValueType: string; ValueData: """{app}\{#MyAppExe}"" ""%1"""
Root: HKLM; Subkey: "SOFTWARE\Classes\SystemFileAssociations\audio\shell\StarPlayer.Play"; ValueType: string; ValueData: "Play with StarPlayer"; Flags: uninsdeletekey
Root: HKLM; Subkey: "SOFTWARE\Classes\SystemFileAssociations\audio\shell\StarPlayer.Play"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExe},0"
Root: HKLM; Subkey: "SOFTWARE\Classes\SystemFileAssociations\audio\shell\StarPlayer.Play\command"; ValueType: string; ValueData: """{app}\{#MyAppExe}"" ""%1"""
Root: HKLM; Subkey: "SOFTWARE\Classes\Directory\shell\StarPlayer.Play"; ValueType: string; ValueData: "Play with StarPlayer"; Flags: uninsdeletekey
Root: HKLM; Subkey: "SOFTWARE\Classes\Directory\shell\StarPlayer.Play"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExe},0"
Root: HKLM; Subkey: "SOFTWARE\Classes\Directory\shell\StarPlayer.Play\command"; ValueType: string; ValueData: """{app}\{#MyAppExe}"" ""%1"""

; --- OpenWithProgids for every supported extension ---
Root: HKLM; Subkey: "SOFTWARE\Classes\.mp4\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.mkv\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.webm\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.avi\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.mov\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.flv\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.wmv\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.ts\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.m2ts\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.mts\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.vob\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.ogv\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.3gp\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.3g2\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.f4v\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.rm\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.rmvb\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.ra\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.ram\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.rv\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.rpm\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.mp3\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.wav\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.flac\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.dsf\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.dff\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.m4a\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.aac\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.ogg\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.oga\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.opus\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.wma\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.ape\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.wv\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.wvc\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.mpc\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.mpp\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.tta\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.ofr\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.shn\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.mka\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.ac3\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.dts\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.dtshd\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.eac3\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.m3u\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.m3u8\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.pls\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.xspf\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
; --- Pro Camera / Broadcast / MXF / Studio Audio formats (KitSlate parity) ---
Root: HKLM; Subkey: "SOFTWARE\Classes\.mxf\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.m4v\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.qt\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.prores\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.braw\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.r3d\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.dv\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.gxf\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.aif\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.aiff\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.caf\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Classes\.bwf\OpenWithProgids"; ValueType: none; ValueName: "StarPlayer.MediaFile"; Flags: uninsdeletevalue

; --- Windows AutoPlay handlers (audio CD + music files arrival) ---
Root: HKLM; Subkey: "SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\AutoplayHandlers\Handlers\StarPlayer.PlayCDAudioOnArrival"; ValueType: string; ValueName: "Action"; ValueData: "Play with StarPlayer"; Flags: uninsdeletekey
Root: HKLM; Subkey: "SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\AutoplayHandlers\Handlers\StarPlayer.PlayCDAudioOnArrival"; ValueType: string; ValueName: "Provider"; ValueData: "{#MyAppShortName}"
Root: HKLM; Subkey: "SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\AutoplayHandlers\Handlers\StarPlayer.PlayCDAudioOnArrival"; ValueType: string; ValueName: "InvokeProgID"; ValueData: "StarPlayer.MediaFile"
Root: HKLM; Subkey: "SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\AutoplayHandlers\Handlers\StarPlayer.PlayCDAudioOnArrival"; ValueType: string; ValueName: "InvokeVerb"; ValueData: "open"
Root: HKLM; Subkey: "SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\AutoplayHandlers\Handlers\StarPlayer.PlayCDAudioOnArrival"; ValueType: string; ValueName: "DefaultIcon"; ValueData: "{app}\{#MyAppExe},0"
Root: HKLM; Subkey: "SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\AutoplayHandlers\Handlers\StarPlayer.PlayMusicFilesOnArrival"; ValueType: string; ValueName: "Action"; ValueData: "Play with StarPlayer"; Flags: uninsdeletekey
Root: HKLM; Subkey: "SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\AutoplayHandlers\Handlers\StarPlayer.PlayMusicFilesOnArrival"; ValueType: string; ValueName: "Provider"; ValueData: "{#MyAppShortName}"
Root: HKLM; Subkey: "SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\AutoplayHandlers\Handlers\StarPlayer.PlayMusicFilesOnArrival"; ValueType: string; ValueName: "InvokeProgID"; ValueData: "StarPlayer.MediaFile"
Root: HKLM; Subkey: "SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\AutoplayHandlers\Handlers\StarPlayer.PlayMusicFilesOnArrival"; ValueType: string; ValueName: "InvokeVerb"; ValueData: "open"
Root: HKLM; Subkey: "SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\AutoplayHandlers\Handlers\StarPlayer.PlayMusicFilesOnArrival"; ValueType: string; ValueName: "DefaultIcon"; ValueData: "{app}\{#MyAppExe},0"
Root: HKLM; Subkey: "SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\AutoplayHandlers\EventHandlers\PlayCDAudioOnArrival"; ValueType: string; ValueName: "StarPlayer.PlayCDAudioOnArrival"; ValueData: ""; Flags: uninsdeletevalue
Root: HKLM; Subkey: "SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\AutoplayHandlers\EventHandlers\PlayMusicFilesOnArrival"; ValueType: string; ValueName: "StarPlayer.PlayMusicFilesOnArrival"; ValueData: ""; Flags: uninsdeletevalue

; --- Shell "Approved" extensions ---
Root: HKLM; Subkey: "SOFTWARE\Microsoft\Windows\CurrentVersion\Shell Extensions\Approved"; ValueType: string; ValueName: "{{7F5A2C10-6E3D-4B8A-9C21-5D4E8F0A1B33}"; ValueData: "StarPlayer Context Menu Handler"
Root: HKLM; Subkey: "SOFTWARE\Microsoft\Windows\CurrentVersion\Shell Extensions\Approved"; ValueType: string; ValueName: "{{D85A7E20-3A2B-4F1E-9C3E-A5B2D1C8E901}"; ValueData: "StarPlayer Media Preview Handler"
Root: HKLM; Subkey: "SOFTWARE\Microsoft\Windows\CurrentVersion\Shell Extensions\Approved"; ValueType: string; ValueName: "{{E72C3B14-98C1-4D6F-B9D0-2C5E7A8B9F02}"; ValueData: "StarPlayer Video Thumbnail Provider"

[Run]
Filename: "{syswow64}\regsvr32.exe"; Parameters: "/s ""{app}\StarPlayerShellExt.dll"""; Flags: runhidden; Check: IsWin64; Tasks: thumbpreview
Filename: "{sys}\regsvr32.exe"; Parameters: "/s ""{app}\StarPlayerShellExt.dll"""; Flags: runhidden; Check: not IsWin64; Tasks: thumbpreview
Filename: "{syswow64}\regsvr32.exe"; Parameters: "/s /n /i:namespace ""{app}\StarPlayerShellExt.dll"""; Flags: runhidden; Check: IsWin64; Tasks: shellnamespace
Filename: "{sys}\regsvr32.exe"; Parameters: "/s /n /i:namespace ""{app}\StarPlayerShellExt.dll"""; Flags: runhidden; Check: not IsWin64; Tasks: shellnamespace
Filename: "{app}\{#MyAppExe}"; Parameters: "--register-alias"; Flags: runhidden; Tasks: clialias
Filename: "{app}\{#MyAppExe}"; Parameters: "--register-wmplayer"; Flags: runhidden; Tasks: wmplayeralias
Filename: "{app}\{#MyAppExe}"; Parameters: "--register-openwith"; Flags: runhidden; Tasks: openwithmedia
Filename: "{syswow64}\regsvr32.exe"; Parameters: "/s /n /i:wic ""{app}\StarPlayerShellExt.dll"""; Flags: runhidden; Check: IsWin64; Tasks: wiccodecs
Filename: "{sys}\regsvr32.exe"; Parameters: "/s /n /i:wic ""{app}\StarPlayerShellExt.dll"""; Flags: runhidden; Check: not IsWin64; Tasks: wiccodecs
Filename: "{syswow64}\regsvr32.exe"; Parameters: "/s /n /i:mft ""{app}\StarPlayerShellExt.dll"""; Flags: runhidden; Check: IsWin64; Tasks: mftcodecs
Filename: "{sys}\regsvr32.exe"; Parameters: "/s /n /i:mft ""{app}\StarPlayerShellExt.dll"""; Flags: runhidden; Check: not IsWin64; Tasks: mftcodecs
Filename: "{app}\{#MyAppExe}"; Parameters: "--register-ffmpeg-path"; Flags: runhidden; Tasks: ffmpegpath
Filename: "{app}\{#MyAppExe}"; Parameters: "--replace-mode=star-only"; Flags: runhidden; Tasks: replacemf
Filename: "{app}\{#MyAppExe}"; Description: "{cm:LaunchProgram,{#MyAppName}}"; Flags: nowait postinstall skipifsilent

[UninstallRun]
Filename: "{syswow64}\regsvr32.exe"; Parameters: "/u /s ""{app}\StarPlayerShellExt.dll"""; Flags: runhidden; Check: IsWin64; RunOnceId: "StarPlayerUnregShellExt64"
Filename: "{sys}\regsvr32.exe"; Parameters: "/u /s ""{app}\StarPlayerShellExt.dll"""; Flags: runhidden; Check: not IsWin64; RunOnceId: "StarPlayerUnregShellExt32"
Filename: "{app}\{#MyAppExe}"; Parameters: "--uninstall-codecs"; Flags: runhidden; RunOnceId: "StarPlayerUninstallIntegration"

[UninstallDelete]
Type: filesandordirs; Name: "{userappdata}\StarPlayer"
