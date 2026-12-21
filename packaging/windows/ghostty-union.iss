#ifndef AppVersion
  #error AppVersion must be passed via /DAppVersion=X.Y.Z
#endif
#ifndef StageDir
  #error StageDir must be passed via /DStageDir=<path>
#endif
#ifndef OutputDir
  #error OutputDir must be passed via /DOutputDir=<path>
#endif

#define AppName "Ghostty Union"
#define AppPublisher "AndrewK4758"
#define AppURL "https://github.com/AndrewK4758/ghostty-union"
#define AppExeName "ghostty-union.exe"

[Setup]
; Immutable AppId -- do not regenerate across releases so upgrades replace cleanly.
AppId={{7B4F8D2E-5C3A-4E91-9A6B-1F8E2C4D7A39}}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName}
AppPublisher={#AppPublisher}
AppPublisherURL={#AppURL}
AppSupportURL={#AppURL}/issues
AppUpdatesURL={#AppURL}/releases
UninstallDisplayName={#AppName}
UninstallDisplayIcon={app}\{#AppExeName}
DefaultDirName={autopf}\{#AppName}
DefaultGroupName={#AppName}
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
CloseApplications=force
CloseApplicationsFilter={#AppExeName}
ChangesEnvironment=yes
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
OutputDir={#OutputDir}
OutputBaseFilename=ghostty-union-{#AppVersion}-windows-x64-setup
SetupIconFile={#StageDir}\ghostty-union.ico
LicenseFile={#SourceDir}\LICENSE
DisableProgramGroupPage=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "addtopath"; Description: "Add {#AppName} to the system PATH (recommended)"; Flags: checkedonce

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\{#AppName}"; Filename: "{app}\{#AppExeName}"; IconFilename: "{app}\ghostty-union.ico"

[Registry]
Root: HKLM; Subkey: "SYSTEM\CurrentControlSet\Control\Session Manager\Environment"; \
    ValueType: expandsz; ValueName: "Path"; ValueData: "{olddata};{app}"; \
    Tasks: addtopath; Check: NeedsAddPath('{app}')

[UninstallRun]
Filename: "{sys}\cmd.exe"; Parameters: "/C exit 0"; Flags: runhidden

[Code]
function NeedsAddPath(Param: string): Boolean;
var
  OrigPath: string;
  NormParam: string;
begin
  Result := True;
  if not RegQueryStringValue(HKEY_LOCAL_MACHINE,
    'SYSTEM\CurrentControlSet\Control\Session Manager\Environment',
    'Path', OrigPath) then
    Exit;
  NormParam := Lowercase(ExpandConstant(Param));
  Result := Pos(';' + NormParam + ';', ';' + Lowercase(OrigPath) + ';') = 0;
end;

procedure RemoveFromSystemPath(Dir: string);
var
  OrigPath: string;
  NewPath: string;
  Parts: TStringList;
  I: Integer;
  Target: string;
begin
  if not RegQueryStringValue(HKEY_LOCAL_MACHINE,
    'SYSTEM\CurrentControlSet\Control\Session Manager\Environment',
    'Path', OrigPath) then
    Exit;
  Target := Lowercase(Dir);
  Parts := TStringList.Create;
  try
    StringChangeEx(OrigPath, ';', #13#10, True);
    Parts.Text := OrigPath;
    NewPath := '';
    for I := 0 to Parts.Count - 1 do
    begin
      if (Parts[I] <> '') and (Lowercase(Parts[I]) <> Target) then
      begin
        if NewPath <> '' then NewPath := NewPath + ';';
        NewPath := NewPath + Parts[I];
      end;
    end;
    RegWriteExpandStringValue(HKEY_LOCAL_MACHINE,
      'SYSTEM\CurrentControlSet\Control\Session Manager\Environment',
      'Path', NewPath);
  finally
    Parts.Free;
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usPostUninstall then
    RemoveFromSystemPath(ExpandConstant('{app}'));
end;
