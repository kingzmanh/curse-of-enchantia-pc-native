; Curse of Enchantia - PC native: installer
; Build: ISCC installer\enchantia.iss   (output: installer\Output\Curse-of-Enchantia-Setup.exe)
; The player supplies their own copy of the DOS game: the 4 floppy disk images (pick disk 1,
; keep all 4 in one folder) or CURSE.EXE of an installed DOS copy.  Setup builds the game
; folder from it, the way the game's own INSTALL.EXE did.
; Silent install: Curse-of-Enchantia-Setup.exe /VERYSILENT /GAMECOPY="C:\path\disk1.img"

#define AppName "Curse of Enchantia"
#define AppVersion "1.0"

[Setup]
AppId={{C0E1A2B3-5D6E-4F70-8C91-E2C4A6B8D0F1}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher=kingzmanh
DefaultDirName={autopf}\Curse of Enchantia
DefaultGroupName=Curse of Enchantia
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
OutputBaseFilename=Curse-of-Enchantia-Setup
SetupIconFile=..\src\rt\enchantia.ico
UninstallDisplayIcon={app}\enchantia.exe
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
DisableProgramGroupPage=yes

[Tasks]
Name: desktopicon; Description: "Create a desktop shortcut"; GroupDescription: "Shortcuts:"

[Files]
Source: "..\enchantia.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\README.md"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\Curse of Enchantia"; Filename: "{app}\enchantia.exe"
Name: "{group}\Read me"; Filename: "{app}\README.md"
Name: "{group}\Uninstall"; Filename: "{uninstallexe}"
Name: "{autodesktop}\Curse of Enchantia"; Filename: "{app}\enchantia.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\enchantia.exe"; Description: "Play Curse of Enchantia now"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
; the game folder (built from your copy) stays: it holds your saved games (game\DATA\curse.sav)
Type: files; Name: "{app}\enchantia.log"
Type: files; Name: "{app}\misses.txt"
Type: filesandordirs; Name: "{app}\screenshots"

[Code]
var
  CopyPage: TInputFileWizardPage;

function InitializeSetup: Boolean;
begin
  Result := True;
  if WizardSilent and not FileExists(ExpandConstant('{param:GAMECOPY|}')) then begin
    Log('Silent install needs /GAMECOPY= pointing at disk 1 image or CURSE.EXE.');
    Result := False;
  end;
end;

procedure InitializeWizard;
begin
  CopyPage := CreateInputFilePage(wpSelectDir,
    'Your copy of the game',
    'The game is built from your own copy of the 1992 DOS version.',
    'Pick disk 1 of your 4 floppy disk images (.img) - keep all 4 images in the same folder - ' +
    'or CURSE.EXE from an installed DOS copy (with its DATA folder next to it).');
  CopyPage.Add('Disk 1 image or CURSE.EXE:', 'Disk images or CURSE.EXE|*.img;*.ima;*.dsk;*.vfd;*.flp;CURSE.EXE;CURSE.1|All files|*.*', '.img');
  CopyPage.Values[0] := ExpandConstant('{param:GAMECOPY|}');
end;

function NextButtonClick(CurPageID: Integer): Boolean;
begin
  Result := True;
  if (CurPageID = CopyPage.ID) and not FileExists(CopyPage.Values[0]) then begin
    MsgBox('Please pick disk 1 image of Curse of Enchantia, or CURSE.EXE from an installed copy.', mbError, MB_OK);
    Result := False;
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Code: Integer;
  App: String;
begin
  if CurStep = ssPostInstall then begin
    App := ExpandConstant('{app}');
    WizardForm.StatusLabel.Caption := 'Building the game from your copy...';
    if not Exec(App + '\enchantia.exe', '--import "' + CopyPage.Values[0] + '"', App, SW_HIDE, ewWaitUntilTerminated, Code) or (Code <> 0) then
      MsgBox('The game could not be built from that copy (see enchantia.log).' + #13#10 +
             'All 4 disk images must be in the same folder. The game will ask again when it starts.', mbError, MB_OK);
  end;
end;
