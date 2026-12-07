; SPDX-License-Identifier: Apache-2.0
; lvdHarness Windows installer (Inno Setup 6.3+ / 7). Build with tools/build_installer.ps1, which stages the binaries,
; data\, samples, documents and licence texts and passes:
;   ISCC /DAppVersion=0.4.0 /DAppVersionFull=0.4.0 /DStageDir=<stage> /DOutDir=<out> installer\lvdharness.iss
; Qt is LGPL-3.0 and ships as separate DLLs (dynamic linking); see THIRD-PARTY-NOTICES.txt.

#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef AppVersionFull
  #define AppVersionFull AppVersion
#endif
#ifndef StageDir
  #error StageDir must be defined (/DStageDir=<folder staged by tools/build_installer.ps1>)
#endif
#ifndef OutDir
  #define OutDir "out"
#endif

#define AppName "lvdHarness"
#define AppPublisher "LVD Systems S.r.l."
#define AppExe "lvdharness.exe"

[Setup]
; The AppId GUID is fixed forever: changing it breaks upgrades and uninstall. ("{{" escapes the brace.)
AppId={{9C2E4B7A-51D3-4E8F-A6B0-3D7F2C1E8A45}
AppName={#AppName}
AppVersion={#AppVersionFull}
AppVerName={#AppName} {#AppVersionFull}
AppPublisher={#AppPublisher}
VersionInfoVersion={#AppVersion}
VersionInfoTextVersion={#AppVersionFull}
VersionInfoProductTextVersion={#AppVersionFull}
VersionInfoCompany={#AppPublisher}
VersionInfoProductName={#AppName}
DefaultDirName={autopf}\{#AppName}
DefaultGroupName={#AppName}
DisableProgramGroupPage=yes
UninstallDisplayIcon={app}\{#AppExe}
UninstallDisplayName={#AppName} {#AppVersionFull}
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
PrivilegesRequiredOverridesAllowed=dialog
ChangesAssociations=yes
CloseApplications=yes
LicenseFile=..\LICENSE
OutputDir={#OutDir}
OutputBaseFilename=lvdharness-{#AppVersionFull}-setup-x64
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
; Code signing: define a SignTool (ISCC /Slvdsign=...) and uncomment. No secrets in this file.
;SignTool=lvdsign $f
;SignedUninstaller=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "italian"; MessagesFile: "compiler:Languages\Italian.isl"

[CustomMessages]
english.DesktopIcon=Create a &desktop shortcut
english.AssocNative=Associate lvdHarness files (.lvdhp projects, .lvdhw harnesses)
english.RemoveUserData=Do you also want to remove your lvdHarness settings?%n%nYour projects are never deleted.
english.Samples=Sample project
italian.DesktopIcon=Crea un collegamento sul &desktop
italian.AssocNative=Associa i file di lvdHarness (.lvdhp progetti, .lvdhw cablaggi)
italian.RemoveUserData=Vuoi rimuovere anche le impostazioni di lvdHarness?%n%nI tuoi progetti non vengono mai eliminati.
italian.Samples=Progetto di esempio

[Tasks]
Name: "desktopicon"; Description: "{cm:DesktopIcon}"; Flags: unchecked
Name: "assocnative"; Description: "{cm:AssocNative}"

[Files]
; Everything staged: lvdharness.exe, lvdharness-cli.exe, Qt and other DLLs, Qt plugins and translations, qt.conf,
; app-local VC++ runtime, data\ (built-in libraries: found next to the exe, infra/paths.h), samples\, doc\,
; LICENSE, LICENSES\ and THIRD-PARTY-NOTICES.txt.
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: recursesubdirs createallsubdirs ignoreversion

[Icons]
Name: "{group}\{#AppName}"; Filename: "{app}\{#AppExe}"
Name: "{group}\{cm:Samples}"; Filename: "{app}\{#AppExe}"; Parameters: """{app}\samples\demo\demo.lvdhp"""
Name: "{group}\Third-party notices"; Filename: "{app}\THIRD-PARTY-NOTICES.txt"
Name: "{group}\{cm:UninstallProgram,{#AppName}}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\{#AppExe}"; Tasks: desktopicon

[Registry]
; HKA = HKLM for a per-machine install, HKCU for a per-user install. Removed on uninstall.
Root: HKA; Subkey: "Software\Classes\.lvdhp"; ValueType: string; ValueData: "lvdHarness.Project"; Flags: uninsdeletevalue uninsdeletekeyifempty; Tasks: assocnative
Root: HKA; Subkey: "Software\Classes\.lvdhw"; ValueType: string; ValueData: "lvdHarness.Harness"; Flags: uninsdeletevalue uninsdeletekeyifempty; Tasks: assocnative
Root: HKA; Subkey: "Software\Classes\lvdHarness.Project"; ValueType: string; ValueData: "lvdHarness Project"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\lvdHarness.Project\DefaultIcon"; ValueType: string; ValueData: "{app}\{#AppExe},0"
Root: HKA; Subkey: "Software\Classes\lvdHarness.Project\shell\open\command"; ValueType: string; ValueData: """{app}\{#AppExe}"" ""%1"""
Root: HKA; Subkey: "Software\Classes\lvdHarness.Harness"; ValueType: string; ValueData: "lvdHarness Harness"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\lvdHarness.Harness\DefaultIcon"; ValueType: string; ValueData: "{app}\{#AppExe},0"
Root: HKA; Subkey: "Software\Classes\lvdHarness.Harness\shell\open\command"; ValueType: string; ValueData: """{app}\{#AppExe}"" ""%1"""
Root: HKA; Subkey: "Software\Classes\Applications\{#AppExe}"; ValueType: string; ValueName: "FriendlyAppName"; ValueData: "{#AppName}"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\Applications\{#AppExe}\shell\open\command"; ValueType: string; ValueData: """{app}\{#AppExe}"" ""%1"""
Root: HKA; Subkey: "Software\Classes\Applications\{#AppExe}\SupportedTypes"; ValueType: string; ValueName: ".lvdhp"; ValueData: ""
Root: HKA; Subkey: "Software\Classes\Applications\{#AppExe}\SupportedTypes"; ValueType: string; ValueName: ".lvdhw"; ValueData: ""

[Run]
Filename: "{app}\{#AppExe}"; Description: "{cm:LaunchProgram,{#AppName}}"; Flags: nowait postinstall skipifsilent

[Code]
// Settings live outside the install folder, in HKCU\Software\LVD Systems\lvdHarness (QSettings). Offer to remove
// them; the default is to keep them (also when silent).
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usPostUninstall then
  begin
    if not UninstallSilent then
      if MsgBox(CustomMessage('RemoveUserData'), mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then
      begin
        RegDeleteKeyIncludingSubkeys(HKCU, 'Software\LVD Systems\lvdHarness');
        RegDeleteKeyIfEmpty(HKCU, 'Software\LVD Systems');
      end;
  end;
end;
