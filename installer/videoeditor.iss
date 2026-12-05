; Inno Setup script for VideoEditor.
; Inputs: staged portable folder (built by scripts/package.ps1), passed as
; StageDir. The staged folder already contains Qt/FFmpeg/OpenCV/ORT runtimes,
; the fail-closed models manifest and app-local VC++ runtime, so the whole
; install is per-user and never needs elevation.

#define MyAppName "VideoEditor"
#define MyAppVersion "0.1.0"
#define MyAppPublisher "VideoEditor"
#ifndef StageDir
#define StageDir "D:\works\VideoEditor\build\dist\stage\VideoEditor"
#endif

[Setup]
AppId={{E9112D73-E143-4DCE-8372-5A30C3D3AAF8}}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher={#MyAppPublisher}
DefaultDirName={autopf}\VideoEditor
PrivilegesRequired=lowest
OutputDir=D:\works\VideoEditor\build\dist
OutputBaseFilename=VideoEditor-{#MyAppVersion}-setup
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
UninstallDisplayIcon={app}\VideoEditor.exe
ArchitecturesInstallIn64BitMode=x64compatible

[Languages]
; ChineseSimplified.isl is an unofficial translation and is not shipped with
; Inno Setup; if it is present, the wizard runs in Chinese. Without it the
; wizard falls back to English, which only affects the one-click install UI.
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "创建桌面快捷方式(&D)"; GroupDescription: "附加图标:"

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: recursesubdirs createallsubdirs ignoreversion

[Icons]
Name: "{autoprograms}\VideoEditor"; Filename: "{app}\VideoEditor.exe"
Name: "{autodesktop}\VideoEditor"; Filename: "{app}\VideoEditor.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\VideoEditor.exe"; Description: "立即运行 {#MyAppName}"; Flags: nowait postinstall skipifsilent
