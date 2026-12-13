; Compiled by build-installer.ps1, which passes AppVersion, AppDir, ContentDir and IconFile.
#ifndef AppVersion
  #error Run installer\build-installer.ps1 instead of compiling this script directly.
#endif

[Setup]
AppId={{5BA9927F-8417-42FA-A571-BE9AB8CF819F}
AppName=SAM - Stickman Animation Maker
AppVersion={#AppVersion}
AppPublisher=Matteo Vittorio Ricciutelli
AppCopyright=Copyright (C) 2026 Matteo Vittorio Ricciutelli
; Per-user install ({autopf} = %LOCALAPPDATA%\Programs), deliberately: it makes {userdocs}
; the documents folder of the user actually installing, and needs no administrator rights.
PrivilegesRequired=lowest
DefaultDirName={autopf}\SAM
DisableProgramGroupPage=yes
; Qt 6 needs Windows 10 and a 64-bit OS
MinVersion=10.0
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
LicenseFile={#AppDir}\LICENSE
SetupIconFile={#IconFile}
UninstallDisplayIcon={app}\SAM.exe
OutputBaseFilename=SAM-{#AppVersion}-setup
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked
; FFmpeg is never bundled (NOTICE.md): this task has winget download the user's own copy.
; Offered only when there is a winget and no ffmpeg yet; SAM itself offers the same install later.
Name: "ffmpeg"; Description: "Download and install FFmpeg with winget (for WMV, GIF and MPEG-4 AVI export)"; \
    GroupDescription: "Optional:"; Check: OfferFfmpegInstall

[Files]
; AppDir includes LICENSE, NOTICE.md and LICENSES\: the license texts and notices the bundled
; libraries require to accompany the binaries (see NOTICE.md) - they must stay in this copy.
Source: "{#AppDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs
; Bundled brushes/patterns/libraries/stick figures go where Widget::CreatePaths() looks.
; They become the user's documents: never overwrite one they already have (they may have
; edited it, e.g. "My brushes.mbrush"), never remove them on uninstall.
Source: "{#ContentDir}\*"; DestDir: "{userdocs}\SAM"; Excludes: ".gitkeep,*.txt"; \
    Flags: recursesubdirs createallsubdirs onlyifdoesntexist uninsneveruninstall skipifsourcedoesntexist
; ...except their credits and license files, which are always brought up to date: they must
; describe the packs as shipped, and nobody edits them.
Source: "{#ContentDir}\*.txt"; DestDir: "{userdocs}\SAM"; \
    Flags: recursesubdirs createallsubdirs ignoreversion uninsneveruninstall skipifsourcedoesntexist

[Icons]
Name: "{autoprograms}\SAM - Stickman Animation Maker"; Filename: "{app}\SAM.exe"
Name: "{autodesktop}\SAM - Stickman Animation Maker"; Filename: "{app}\SAM.exe"; Tasks: desktopicon

[Run]
; same command as FfmpegInstallCommand() in ffmpegexport.cpp: a portable per-user package, so no
; administrator rights; hidden, so the agreement flags keep it from waiting on a question.
; A failure is not reported here: SAM finds no ffmpeg and offers the install again.
Filename: "winget.exe"; \
    Parameters: "install --exact --id Gyan.FFmpeg.Essentials --source winget --accept-source-agreements --accept-package-agreements --disable-interactivity"; \
    StatusMsg: "Installing FFmpeg..."; Tasks: ffmpeg; Flags: runhidden waituntilterminated
Filename: "{app}\SAM.exe"; Description: "{cm:LaunchProgram,SAM - Stickman Animation Maker}"; Flags: nowait postinstall skipifsilent

[InstallDelete]
; versions up to 0.12 extracted this AVI helper next to SAM.exe at run time; SAM now writes
; AVI files itself, so an upgrade removes the leftover copy
Type: files; Name: "{app}\image2Avi.exe"

[Code]
// The FFmpeg task is offered when winget exists and no ffmpeg is known: none on PATH, and
// none remembered by an earlier SAM ("FFMPEG path" in config.json, see Widget::WriteJson()).
function OfferFfmpegInstall: Boolean;
var
  Config: AnsiString;
begin
  Result := (FileSearch('winget.exe', GetEnv('PATH')) <> '') and (FileSearch('ffmpeg.exe', GetEnv('PATH')) = '');
  if Result and LoadStringFromFile(ExpandConstant('{userdocs}\SAM\config.json'), Config) then
    Result := Pos('ffmpeg.exe', Lowercase(String(Config))) = 0;
end;
