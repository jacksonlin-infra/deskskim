; DeskSkim Windows installer. package_windows.py stages the program folder and runs ISCC with:
;   /DAppVersion=0.3.0 /DSourceDir=<staged DeskSkim folder> /DOutputDir=<folder> /DOutputBase=<file name without .exe>
; Settings, certificates and the pairing key stay in %APPDATA%\DeskSkim; installing, upgrading and uninstalling
; leave them alone.

#ifndef AppVersion
  #error Pass /DAppVersion
#endif
#ifndef SourceDir
  #error Pass /DSourceDir
#endif
#ifndef OutputDir
  #define OutputDir "."
#endif
#ifndef OutputBase
  #define OutputBase "DeskSkim-" + AppVersion + "-windows-x64-setup"
#endif
; Every DeskSkim program. Windows cannot replace or remove a program that still runs. package_windows.py checks this list.
#define StopPrograms "/F /T /IM deskskim.exe /IM deskskim-core.exe /IM deskskim-clipboard.exe /IM deskskim-audio-receiver.exe /IM deskskim-daemon.exe /IM deskskim-phone.exe"

[Setup]
; Keep this id: Windows uses it to find the installed copy for upgrades and uninstalling.
AppId={{5B3E6C1A-8F2D-4E7B-9C41-D2A6F0E83B57}
AppName=DeskSkim
AppVersion={#AppVersion}
AppVerName=DeskSkim {#AppVersion}
AppPublisher=DeskSkim Developers
AppPublisherURL=https://github.com/jacksonlin-infra/deskskim
AppSupportURL=https://github.com/jacksonlin-infra/deskskim/issues
VersionInfoVersion={#AppVersion}
DefaultDirName={autopf}\DeskSkim
DisableProgramGroupPage=yes
; Program Files, the firewall rules and the optional login-screen service need an administrator.
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
OutputDir={#OutputDir}
OutputBaseFilename={#OutputBase}
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
UninstallDisplayIcon={app}\deskskim.exe
UninstallDisplayName=DeskSkim
CloseApplications=force
RestartApplications=no
SetupLogging=yes

[Languages]
#if FileExists(CompilerPath + "Languages\ChineseSimplified.isl")
Name: "chinesesimplified"; MessagesFile: "compiler:Languages\ChineseSimplified.isl"
#elif FileExists(CompilerPath + "Languages\Unofficial\ChineseSimplified.isl")
Name: "chinesesimplified"; MessagesFile: "compiler:Languages\Unofficial\ChineseSimplified.isl"
#endif
Name: "english"; MessagesFile: "compiler:Default.isl"

[CustomMessages]
english.DesktopIcon=Create a desktop shortcut
english.LaunchApp=Open DeskSkim
#if FileExists(CompilerPath + "Languages\ChineseSimplified.isl") || FileExists(CompilerPath + "Languages\Unofficial\ChineseSimplified.isl")
chinesesimplified.DesktopIcon=创建桌面快捷方式
chinesesimplified.LaunchApp=打开 DeskSkim
#endif

[Tasks]
Name: "desktopicon"; Description: "{cm:DesktopIcon}"; Flags: unchecked

[InstallDelete]
; Files from an older version that this one no longer ships.
Type: filesandordirs; Name: "{app}\plugins"
Type: filesandordirs; Name: "{app}\translations"

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\DeskSkim"; Filename: "{app}\deskskim.exe"
Name: "{autodesktop}\DeskSkim"; Filename: "{app}\deskskim.exe"; Tasks: desktopicon

[Run]
; Let other computers reach the core, and phones the phone transfer, on the local network without a firewall prompt.
; Both rules have the same name, so deleting that name first clears what any earlier version added.
; Phones are allowed on private networks only. Never widen this to public ones: anyone can join those.
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""DeskSkim"""; Flags: runhidden waituntilterminated
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall add rule name=""DeskSkim"" dir=in action=allow program=""{app}\deskskim-core.exe"" enable=yes profile=private,domain"; Flags: runhidden waituntilterminated
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall add rule name=""DeskSkim"" description=""Phone file transfer"" dir=in action=allow program=""{app}\deskskim-phone.exe"" enable=yes profile=private"; Flags: runhidden waituntilterminated
Filename: "{sys}\sc.exe"; Parameters: "start DeskSkim"; Flags: runhidden waituntilterminated; Check: ServiceWasRunning
Filename: "{app}\deskskim.exe"; Description: "{cm:LaunchApp}"; Flags: nowait postinstall skipifsilent runasoriginaluser

[UninstallRun]
Filename: "{sys}\sc.exe"; Parameters: "stop DeskSkim"; Flags: runhidden waituntilterminated; RunOnceId: "StopService"
Filename: "{sys}\sc.exe"; Parameters: "delete DeskSkim"; Flags: runhidden waituntilterminated; RunOnceId: "DeleteService"
Filename: "{sys}\taskkill.exe"; Parameters: "{#StopPrograms}"; Flags: runhidden waituntilterminated; RunOnceId: "StopPrograms"
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""DeskSkim"""; Flags: runhidden waituntilterminated; RunOnceId: "FirewallRule"
; On a public network Windows can ask about the phone transfer. It keeps the answer as rules named after the program.
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""deskskim-phone.exe"" program=""{app}\deskskim-phone.exe"""; Flags: runhidden waituntilterminated; RunOnceId: "PhoneFirewallRules"

[Code]
var
  ServiceInstalled: Boolean;

// The app keeps this service running while the login-screen option is on, so start it again if it exists.
function ServiceWasRunning: Boolean;
begin
  Result := ServiceInstalled;
end;

// Stop the login-screen service and every DeskSkim program before files are replaced, so an upgrade never
// leaves an old core or helper running against new files. The service is started again after installing.
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Code: Integer;
begin
  ServiceInstalled := Exec(ExpandConstant('{sys}\sc.exe'), 'query DeskSkim', '', SW_HIDE, ewWaitUntilTerminated, Code)
    and (Code = 0);
  if ServiceInstalled then
    Exec(ExpandConstant('{sys}\sc.exe'), 'stop DeskSkim', '', SW_HIDE, ewWaitUntilTerminated, Code);
  Exec(ExpandConstant('{sys}\taskkill.exe'),
    '{#StopPrograms}',
    '', SW_HIDE, ewWaitUntilTerminated, Code);
  Sleep(500);
  Result := '';
end;
