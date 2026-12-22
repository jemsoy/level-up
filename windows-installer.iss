[Setup]
AppId=com.jemsii.levelup
AppName=Level Up
AppVersion={#Version}
AppPublisher=Jemsii
DefaultDirName={commoncf64}\VST3\Level Up.vst3
DisableDirPage=yes
DisableProgramGroupPage=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir=.
OutputBaseFilename=Level-Up-Setup
UninstallFilesDir={commonappdata}\Jemsii\Level Up

[Files]
Source: "build\LevelUp_artefacts\Release\VST3\Level Up.vst3\*"; DestDir: "{app}"; Flags: recursesubdirs ignoreversion
