; SIDstring for Windows: the standalone app and the VST3, in one installer. Adapted from SIDwire's.
; Built by tools/make_release_windows.ps1 (and the Windows CI job on a v* tag):
;   iscc /DAppVersion=<version> /DArtefacts=<...\SidString_artefacts\Release> /DOutDir=<dist> sidstring.iss
; Output: SIDstring-<version>-Setup.exe. Installs for all users (needs admin): the app in
; Program Files\SIDstring, the plug-in in Common Files\VST3, and a firewall rule so the app can
; receive the C64U's audio stream (UDP).

#ifndef AppVersion
  #error Pass /DAppVersion=x.y.z
#endif
#ifndef Artefacts
  #error Pass /DArtefacts=<path to SidString_artefacts\Release>
#endif
#ifndef OutDir
  #define OutDir "..\..\dist"
#endif

[Setup]
; never change AppId: it is how Windows knows a new version replaces the old one
AppId={{A4E994C4-EF8A-44DD-A493-2ED59F7E7838}
AppName=SIDstring
AppVersion={#AppVersion}
AppVerName=SIDstring {#AppVersion}
AppPublisher=dantaipan
AppPublisherURL=https://github.com/dantaipan/sidstring
AppSupportURL=https://github.com/dantaipan/sidstring/issues
AppUpdatesURL=https://github.com/dantaipan/sidstring/releases
DefaultDirName={autopf}\SIDstring
DefaultGroupName=SIDstring
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
OutputDir={#OutDir}
OutputBaseFilename=SIDstring-{#AppVersion}-Setup
SetupIconFile=sidstring.ico
UninstallDisplayIcon={app}\SIDstring.exe
LicenseFile=..\..\LICENSE
InfoAfterFile=readme.txt
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
CloseApplications=yes
RestartApplications=no

[Components]
Name: "app"; Description: "SIDstring app"; Types: full compact custom; Flags: fixed
Name: "vst3"; Description: "VST3 plug-in (for your DAW), in Common Files\VST3"; Types: full

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#Artefacts}\Standalone\SIDstring.exe"; DestDir: "{app}"; Components: app; Flags: ignoreversion
Source: "readme.txt"; DestDir: "{app}"; DestName: "Read Me.txt"; Components: app; Flags: ignoreversion
Source: "{#Artefacts}\VST3\SIDstring.vst3\*"; DestDir: "{commoncf64}\VST3\SIDstring.vst3"; Components: vst3; \
    Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\SIDstring"; Filename: "{app}\SIDstring.exe"
Name: "{group}\SIDstring Read Me"; Filename: "{app}\Read Me.txt"
Name: "{group}\Uninstall SIDstring"; Filename: "{uninstallexe}"
Name: "{autodesktop}\SIDstring"; Filename: "{app}\SIDstring.exe"; Tasks: desktopicon

[Run]
; the app receives the C64U's audio over UDP (Match the SIDs, Stream C64U audio): let it through
; without Windows asking
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""SIDstring"""; \
    Flags: runhidden waituntilterminated
Filename: "{sys}\netsh.exe"; \
    Parameters: "advfirewall firewall add rule name=""SIDstring"" dir=in action=allow program=""{app}\SIDstring.exe"" protocol=UDP profile=private,domain enable=yes"; \
    Flags: runhidden waituntilterminated; StatusMsg: "Allowing SIDstring to receive the C64U's audio..."
Filename: "{app}\SIDstring.exe"; Description: "{cm:LaunchProgram,SIDstring}"; Flags: nowait postinstall skipifsilent

[UninstallRun]
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""SIDstring"""; \
    Flags: runhidden waituntilterminated; RunOnceId: "SIDstringFirewall"

[UninstallDelete]
Type: filesandordirs; Name: "{commoncf64}\VST3\SIDstring.vst3"
