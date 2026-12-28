[Setup]
AppName=Trap Drums
AppVersion=1.0.0
DefaultDirName={commoncf64}\VST3
DisableDirPage=yes
OutputDir=dist
OutputBaseFilename=TrapDrums-Setup
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible

[Files]
Source: "build\TrapDrums_artefacts\Release\VST3\Trap Drums.vst3\*"; DestDir: "{commoncf64}\VST3\Trap Drums.vst3"; Flags: recursesubdirs ignoreversion
