#ifndef AppVersion
  #error AppVersion must be passed via /DAppVersion=X.Y.Z
#endif
#ifndef StageDir
  #error StageDir must be passed via /DStageDir=<path>
#endif
#ifndef SourceDir
  #error SourceDir must be passed via /DSourceDir=<path>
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
; Note: Inno Setup escapes only '{{' -> '{'; a single trailing '}' is literal.
AppId={{7B4F8D2E-5C3A-4E91-9A6B-1F8E2C4D7A39}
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
    ValueType: expandsz; ValueName: "Path"; ValueData: "{code:AppendAppToPath|{olddata}}"; \
    Tasks: addtopath; Check: NeedsAddPath('{app}')

[Code]
function NormalizePathEntry(Entry: string): string;
begin
  Result := Trim(Entry);
  if (Length(Result) >= 2) and (Result[1] = '"') and (Result[Length(Result)] = '"') then
    Result := Copy(Result, 2, Length(Result) - 2);
  while (Length(Result) > 3) and (Result[Length(Result)] = '\') do
    Delete(Result, Length(Result), 1);
  Result := Lowercase(Result);
end;

function SplitPathEntries(Raw: string): TStringList;
var
  I: Integer;
  InQuotes: Boolean;
  Current: string;
begin
  Result := TStringList.Create;
  InQuotes := False;
  Current := '';
  for I := 1 to Length(Raw) do
  begin
    if Raw[I] = '"' then
      InQuotes := not InQuotes;
    if (Raw[I] = ';') and (not InQuotes) then
    begin
      if Trim(Current) <> '' then Result.Add(Trim(Current));
      Current := '';
    end
    else
      Current := Current + Raw[I];
  end;
  if Trim(Current) <> '' then Result.Add(Trim(Current));
end;

function AppendAppToPath(OldData: string): string;
var
  Trimmed: string;
  AppDir: string;
begin
  AppDir := ExpandConstant('{app}');
  Trimmed := Trim(OldData);
  if Trimmed = '' then
    Result := AppDir
  else if Trimmed[Length(Trimmed)] = ';' then
    Result := Trimmed + AppDir
  else
    Result := Trimmed + ';' + AppDir;
end;

function NeedsAddPath(Param: string): Boolean;
var
  OrigPath: string;
  Parts: TStringList;
  I: Integer;
  Target: string;
begin
  Result := True;
  if not RegQueryStringValue(HKEY_LOCAL_MACHINE,
    'SYSTEM\CurrentControlSet\Control\Session Manager\Environment',
    'Path', OrigPath) then
    Exit;
  Target := NormalizePathEntry(ExpandConstant(Param));
  Parts := SplitPathEntries(OrigPath);
  try
    for I := 0 to Parts.Count - 1 do
    begin
      if NormalizePathEntry(Parts[I]) = Target then
      begin
        Result := False;
        Exit;
      end;
    end;
  finally
    Parts.Free;
  end;
end;

procedure RemoveFromSystemPath(Dir: string);
var
  OrigPath: string;
  NewPath: string;
  Parts: TStringList;
  I: Integer;
  Target: string;
  Changed: Boolean;
begin
  if not RegQueryStringValue(HKEY_LOCAL_MACHINE,
    'SYSTEM\CurrentControlSet\Control\Session Manager\Environment',
    'Path', OrigPath) then
    Exit;
  Target := NormalizePathEntry(Dir);
  Parts := SplitPathEntries(OrigPath);
  Changed := False;
  NewPath := '';
  try
    for I := 0 to Parts.Count - 1 do
    begin
      if NormalizePathEntry(Parts[I]) = Target then
        Changed := True
      else
      begin
        if NewPath <> '' then NewPath := NewPath + ';';
        NewPath := NewPath + Parts[I];
      end;
    end;
    if Changed then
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
