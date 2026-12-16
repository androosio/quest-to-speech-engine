; The StyleTTS2 voices' setup: QuestToSpeechVoices-Setup.exe. tools\Build-Installer.ps1 compiles it (see common.iss).
;
; It installs the engine (the signed release package: st2sapi.dll, onnxruntime, espeak-ng and its data, engine.cer,
; install.ps1, licences) and the voices' small files (style files, model.txt, espeak.txt: installer\build\voices) to
; C:\Program Files\Quest To Speech by default (where install.ps1 installs too), or to the folder the player chooses on
; a first install (the folder page; /DIR= for a silent one); downloads the accent-group models (~160-190 MB
; each) from Hugging Face (Source, at the commit Revision, each checked by its SHA-256), or takes them from a voices\
; folder beside the setup; then trusts engine.cer and registers the engine and one Windows voice per styles\<voice>
; folder (all of them anew, so the tokens always match the folders), as install.ps1 does, but in this script: no
; PowerShell, so the same setup also installs under Wine and Proton, which have none.
;
; Voices installed already (by a setup or by install.ps1): it offers to update only what changed or to reinstall all.
; voices-installed.txt in the install folder (written as files are installed: <sha256> <size> <file>) spares hashing
; the models each time; without it (install.ps1's install) they are hashed once, on a progress page.

#include "common.iss"
; Source, Revision, Placeholder, GroupCount, VoiceCount, ModelCount, DownloadSize, DownloadBytes, VoicesVersion, and the
; voices' small files ([Files]), as the build writes them.
#include Build + "\voices.iss"

[Setup]
AppId={#AppId}
AppName={#AppName}
AppVersion={#Version}
AppPublisher={#Publisher}
VersionInfoVersion={#Version}
UninstallDisplayName={#AppName}
UninstallDisplayIcon={uninstallexe}
; install.ps1's folder by default (InitializeWizard: the old default, StyleTTS2 Voices, on some PCs): the setup and install.ps1 each find the other's install there. A first install asks
; for the folder (the engine reads every path from the voices' registry values, so any folder does); a later setup
; installs where the last one did, without asking (InitializeWizard holds /DIR= to that too). To move the voices:
; uninstall, then install.
DefaultDirName={commonpf64}\{#AppDirName}
DisableDirPage=auto
UsePreviousAppDir=yes
; A local drive only: WoW loads the engine from there every time it starts.
AllowUNCPath=no
AllowNetworkDrive=no
DisableProgramGroupPage=yes
DisableWelcomePage=no
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
; WoW keeps the engine loaded: PrepareToInstall asks to close it, rather than Windows' Restart Manager.
CloseApplications=no
OutputBaseFilename={#SetupName}
SetupIconFile=art\icon.ico
WizardStyle=modern dark includetitlebar
; One per display scale (100-250 %): Setup picks the nearest, so the name is never shrunk (art\make_art.py).
WizardImageFile=art\wizard.png,art\wizard-205.png,art\wizard-246.png,art\wizard-328.png,art\wizard-410.png
WizardSmallImageFile=art\wizard-small.png
Compression=lzma2/ultra64
SolidCompression=yes
; The models it downloads (InstallModels, not [Files] entries, so not counted otherwise).
ExtraDiskSpaceRequired={#DownloadBytes}
#ifdef SignCertum
; tools\Build-Installer.ps1 -Certum passes the command (tools\Sign-Certum.ps1).
SignTool=certum
SignedUninstaller=yes
#endif

[Messages]
SetupAppTitle={#AppName}
SetupWindowTitle={#AppName}
WelcomeLabel1=Quest To Speech: StyleTTS2 voices
#if Placeholder
WelcomeLabel2=TEST BUILD: its models' source is a placeholder (installer\voices-source.json), so it can only install models from a voices folder beside it.%n%nThis installs the StyleTTS2 voice engine and {#VoiceCount} voices ({#GroupCount} accent-group models, {#DownloadSize}) as Windows voices that World of Warcraft speaks with, for the Quest To Speech addon.%n%nAll voices are synthesised by AI (StyleTTS2, Breeze TTS). The voice models are derived from Breeze TTS 2 by BreezeBlue and licensed for research and non-commercial use only (licenses\LICENSE-BREEZE.txt in the install folder).
#else
WelcomeLabel2=This installs the StyleTTS2 voice engine and {#VoiceCount} voices ({#GroupCount} accent-group models, {#DownloadSize}, downloaded from Hugging Face) as Windows voices that World of Warcraft speaks with, for the Quest To Speech addon.%n%nIf they are installed already, only the models that changed are downloaded.%n%nAll voices are synthesised by AI (StyleTTS2, Breeze TTS). The voice models are derived from Breeze TTS 2 by BreezeBlue and licensed for research and non-commercial use only (licenses\LICENSE-BREEZE.txt in the install folder).
#endif
FinishedHeadingLabel=Your quest givers have a voice
FinishedLabel=Start World of Warcraft with the Quest To Speech addon.%n%nWoW looks for voices when it starts: restart it if it was running.

[Files]
; The release package as the zip has it, but install.ps1 from this commit (kept for a manual reinstall or -Test).
Source: "{#Engine}\*"; DestDir: "{app}"; Excludes: "install.ps1,*.obj,*.exp,*.lib,*.pdb,*.wav,st2say.exe,\models,\styles,\voices-list"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#RepoRoot}\install.ps1"; DestDir: "{app}"; Flags: ignoreversion
; (The voices' small files: in voices.iss.)

[UninstallDelete]
Type: filesandordirs; Name: "{app}\models"
Type: filesandordirs; Name: "{app}\styles"
Type: filesandordirs; Name: "{app}\downloads"
Type: files; Name: "{app}\voices-installed.txt"
; (register.log: written by older setups.)
Type: files; Name: "{app}\register.log"
; The engine's own files, in the profile of whoever uninstalls: its caches of the models' optimised graphs (~200 MB a
; model, and one more for every model update: gigabytes) and its log.
Type: files; Name: "{localappdata}\StyleTTS2 Voices\*.ort"
Type: files; Name: "{localappdata}\StyleTTS2 Voices\st2sapi.log"
Type: files; Name: "{localappdata}\StyleTTS2 Voices\st2sapi.log.old"
Type: dirifempty; Name: "{localappdata}\StyleTTS2 Voices"


[Code]
type
  { A file of the voices (installer\voices-info.txt), and what is installed in its place. }
  TVoiceFile = record
    Group: String;      { its accent group (folder on Hugging Face) }
    Path: String;       { on Hugging Face: <group>/<model>.onnx (+ .interj), <group>/styles/<voice>/<file> }
    Dest: String;       { in the install folder: models\<model>.onnx (+ .interj), styles\<voice>\<file> }
    Hash: String;       { SHA-256 }
    Size: Int64;
    Model: Boolean;     { a model, downloaded; else a small file this setup holds }
    Installed: String;  { the installed file's SHA-256 ('' none, '-' unreadable), by Scan }
    InstalledSize: Integer;
  end;

const
  ManifestName = 'voices-installed.txt';
  OrtListName = 'models\ort-files.txt';
  { The first line of ort-files.txt. Change it only for an engine whose onnxruntime cannot open the .ort files an earlier
    one wrote (test a new onnxruntime on old files): every player then downloads all the models again. }
  OrtFormat = '# onnxruntime format 1';

var
  VoiceFiles: array of TVoiceFile;
  VoiceGroups: TStringList;  { accent groups, in order }
  VoiceDirs: TStringList;    { the voices (styles\<voice>) this setup installs }
  SmallDests: TStringList;   { every small file's Dest }
  Unlisted: TStringList;     { installed and not in this setup: 'models\<x>.onnx', 'styles\<voice>' }
  ModelsFailed: Boolean;     { a model could not be prepared, and the player stopped trying (PrepareOrtModels) }
  VoicesInstalled: Boolean;  { models or voices in the install folder before this setup installs }
  Scanned: Boolean;
  ScannedPath: String;       { the install folder Scan looked at: chosen anew on the folder page, it is scanned again }
  ModePage: TInputOptionWizardPage;
  Uninstalling: Boolean;  { the uninstaller was started from the mode page: the setup closes without asking }
  UninstallChoice: Integer;  { the mode page's Uninstall choice; -1 when there is no uninstaller }
  RemoveOldBox: TNewCheckBox;
  StatusMemo: TNewMemo;
  SourceLabel: TNewStaticText;  { on the installing page: where the model being installed comes from }
  DownloadingName, DownloadingCount: String;  { for DownloadProgress: "british", "2 of 9" }

{ The install folder: the folder page's (the default, the last setup's or /DIR= until the player chooses there; it is
  the app constant's folder once the setup installs), and the uninstaller's. }
function AppPath: String;
begin
  if IsUninstaller then Result := ExpandConstant('{app}')
  else Result := WizardDirValue;
end;

{ Where the installed setup put the voices, as its uninstall entry has it; '' when no setup installed them. }
function PreviousPath: String;
begin
  Result := '';
  if RegQueryStringValue(HKLM64, 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{' + '{#AppGuid}' + '}_is1',
                         'Inno Setup: App Path', Result) then
    Result := RemoveBackslashUnlessRoot(Result);
end;

function InstalledPath(Dest: String): String;
begin
  Result := AppPath + '\' + Dest;
end;

function Backslashed(S: String): String;
var
  T: String;
begin
  T := S;
  StringChangeEx(T, '/', '\', True);
  Result := T;
end;

procedure AddFile(Group, Path, Dest, Hash: String; Size: Int64; Model: Boolean);
var
  N, Slash: Integer;
  Voice: String;
begin
  N := GetArrayLength(VoiceFiles);
  SetArrayLength(VoiceFiles, N + 1);
  VoiceFiles[N].Group := Group;
  VoiceFiles[N].Path := Path;
  VoiceFiles[N].Dest := Dest;
  VoiceFiles[N].Hash := Lowercase(Hash);
  VoiceFiles[N].Size := Size;
  VoiceFiles[N].Model := Model;
  VoiceFiles[N].Installed := '';
  VoiceFiles[N].InstalledSize := 0;
  if VoiceGroups.IndexOf(Group) < 0 then VoiceGroups.Add(Group);
  if not Model then SmallDests.Add(Dest);
  if not Model and (CompareText(Copy(Dest, 1, Length('styles\')), 'styles\') = 0) then begin
    { styles\<voice>\<file> (else models\<model>.interj, the model's marker) }
    Voice := Copy(Dest, Length('styles\') + 1, Length(Dest));
    Slash := Pos('\', Voice);
    if Slash > 0 then Voice := Copy(Voice, 1, Slash - 1);
    if VoiceDirs.IndexOf(Voice) < 0 then VoiceDirs.Add(Voice);
  end;
end;

{ AddVoiceFiles: an AddFile per file, as the build writes them. }
#include Build + "\voices-code.iss"

{ Where a model is downloaded from: its file on Hugging Face, at the commit the setup was built with. }
function ModelUrl(I: Integer): String;
begin
  Result := '{#Source}/resolve/{#Revision}/' + VoiceFiles[I].Path;
end;

{ Where a model is taken from instead, when it is there (and is the published file): a voices folder beside the setup. }
function BesidePath(I: Integer): String;
begin
  Result := ExpandConstant('{src}\voices\') + Backslashed(VoiceFiles[I].Path);
end;

{ Where a model waits until every model is here: kept if the setup stops, for the next one to use. }
function StagePath(I: Integer): String;
begin
  Result := AppPath + '\downloads\' + Backslashed(VoiceFiles[I].Path);
end;

function HashOk(FileName, Hash: String): Boolean;
begin
  Result := False;
  if not FileExists(FileName) then Exit;
  try
    Result := CompareText(GetSHA256OfFile(FileName), Hash) = 0;
  except
    Log('Hashing ' + FileName + ' failed: ' + GetExceptionMessage);
  end;
end;

{ Whether the install folder has models or voices (by install.ps1 or a setup). Only beside the engine: a chosen
  folder that happens to have a models or styles folder of something else is not an install, and nothing of it is
  ever offered for removal. }
function DetectVoices: Boolean;
var
  Found: TFindRec;
begin
  Result := False;
  if not FileExists(AppPath + '\st2sapi.dll') then Exit;
  if FindFirst(AppPath + '\models\*.onnx', Found) then begin
    Result := True;
    FindClose(Found);
  end else if FindFirst(AppPath + '\models\*.ort', Found) then begin
    Result := True;
    FindClose(Found);
  end;
  if (not Result) and FindFirst(AppPath + '\styles\*', Found) then
    try
      repeat
        if (Found.Attributes and FILE_ATTRIBUTE_DIRECTORY <> 0) and (Found.Name <> '.') and (Found.Name <> '..') then
          Result := True;
      until Result or not FindNext(Found);
    finally
      FindClose(Found);
    end;
end;

{ Whether there are voices installed and this setup has voices of its own (an engine-only setup leaves them alone). }
function CanChoose: Boolean;
begin
  Result := VoicesInstalled and (GetArrayLength(VoiceFiles) > 0);
end;

function FullReinstall: Boolean;
begin
  Result := CanChoose and ModePage.Values[1];
end;

{ Whether the installed models and voices this setup does not have are removed. }
function RemoveOld: Boolean;
begin
  Result := CanChoose and (FullReinstall or RemoveOldBox.Checked);
end;

{ A file's size, from its folder's listing; False if it is not there. Not FileSize, which opens the file: the first time
  a file is opened Windows takes ~2 ms over it (its virus scanner), 3-4 s for all the voices' files. }
function ListedSize(FileName: String; var Size: Integer): Boolean;
var
  Found: TFindRec;
begin
  Result := FindFirst(FileName, Found);
  if not Result then Exit;
  Size := Found.SizeLow;
  FindClose(Found);
end;

{ The hash voices-installed.txt has for a file, if its size still matches: '' when none. }
function ManifestHash(Manifest: TStringList; Dest: String; Size: Integer): String;
var
  I, Tab: Integer;
  Line, Hash, Rest: String;
begin
  Result := '';
  for I := 0 to Manifest.Count - 1 do begin
    Line := Manifest[I];
    Tab := Pos(#9, Line);
    if (Tab = 0) or (Copy(Line, 1, 1) = '#') then Continue;
    Hash := Copy(Line, 1, Tab - 1);
    Rest := Copy(Line, Tab + 1, Length(Line));
    Tab := Pos(#9, Rest);
    if Tab = 0 then Continue;
    if (CompareText(Copy(Rest, Tab + 1, Length(Rest)), Dest) = 0) and (StrToIntDef(Copy(Rest, 1, Tab - 1), -1) = Size) then begin
      Result := Hash;
      Exit;
    end;
  end;
end;

{ The hash and size voices-installed.txt has for a model's .onnx, which is gone once its .ort is made: False when none. }
function RecordedModel(Manifest: TStringList; Dest: String; var Hash: String; var Size: Integer): Boolean;
var
  I, Tab: Integer;
  Line, Rest: String;
begin
  Result := False;
  for I := 0 to Manifest.Count - 1 do begin
    Line := Manifest[I];
    Tab := Pos(#9, Line);
    if (Tab = 0) or (Copy(Line, 1, 1) = '#') then Continue;
    Rest := Copy(Line, Tab + 1, Length(Line));
    Hash := Copy(Line, 1, Tab - 1);
    Tab := Pos(#9, Rest);
    if (Tab > 0) and (CompareText(Copy(Rest, Tab + 1, Length(Rest)), Dest) = 0) then begin
      Size := StrToIntDef(Copy(Rest, 1, Tab - 1), 0);
      Result := True;
      Exit;
    end;
  end;
end;

{ The .ort files PrepareOrtModels made, a "<size> <file>" line each (tab-separated), in OrtFormat: empty when there is no
  such list or it is of another format. }
procedure LoadOrtList(List: TStringList);
begin
  List.Clear;
  if not FileExists(AppPath + '\' + OrtListName) then Exit;
  try
    List.LoadFromFile(AppPath + '\' + OrtListName);
  except
    Log('Reading ' + OrtListName + ' failed: ' + GetExceptionMessage);
  end;
  if (List.Count = 0) or (List[0] <> OrtFormat) then List.Clear;
end;

{ Whether a model (models\<model>.onnx) is there as the .ort made from it, whole. }
function OrtInstalled(List: TStringList; Dest: String): Boolean;
var
  Ort: String;
  Size: Integer;
begin
  Ort := ChangeFileExt(Dest, '.ort');
  Result := ListedSize(InstalledPath(Ort), Size) and (List.IndexOf(IntToStr(Size) + #9 + ExtractFileName(Ort)) >= 0);
end;

procedure SaveManifest;
var
  Lines: TStringList;
  I: Integer;
begin
  ForceDirectories(AppPath);
  Lines := TStringList.Create;
  try
    Lines.Add('# The voice files the Quest To Speech StyleTTS2 Voices setup installed: <sha256> <size> <file>, tab-separated.');
    Lines.Add('# The next setup reads it to download only the models that changed.');
    for I := 0 to GetArrayLength(VoiceFiles) - 1 do
      if (VoiceFiles[I].Installed <> '') and (VoiceFiles[I].Installed <> '-') then
        Lines.Add(VoiceFiles[I].Installed + #9 + IntToStr(VoiceFiles[I].InstalledSize) + #9 + VoiceFiles[I].Dest);
    Lines.SaveToFile(AppPath + '\' + ManifestName);
  finally
    Lines.Free;
  end;
end;

{ The installed models and voices this setup does not have. }
procedure FindUnlisted;
var
  Found: TFindRec;
  I: Integer;
  Listed: Boolean;
  Onnx: String;
begin
  Unlisted.Clear;
  if FindFirst(AppPath + '\models\*.onnx', Found) then
    try
      repeat
        Listed := False;
        for I := 0 to GetArrayLength(VoiceFiles) - 1 do
          if VoiceFiles[I].Model and (CompareText(VoiceFiles[I].Dest, 'models\' + Found.Name) = 0) then Listed := True;
        if not Listed then Unlisted.Add('models\' + Found.Name);
      until not FindNext(Found);
    finally
      FindClose(Found);
    end;
  if FindFirst(AppPath + '\models\*.ort', Found) then  { the same for those whose .onnx is gone }
    try
      repeat
        Onnx := 'models\' + ChangeFileExt(Found.Name, '.onnx');
        Listed := Unlisted.IndexOf(Onnx) >= 0;
        for I := 0 to GetArrayLength(VoiceFiles) - 1 do
          if VoiceFiles[I].Model and (CompareText(VoiceFiles[I].Dest, Onnx) = 0) then Listed := True;
        if not Listed then Unlisted.Add(Onnx);
      until not FindNext(Found);
    finally
      FindClose(Found);
    end;
  if FindFirst(AppPath + '\styles\*', Found) then
    try
      repeat
        if (Found.Attributes and FILE_ATTRIBUTE_DIRECTORY <> 0) and (Found.Name <> '.') and (Found.Name <> '..') and
           (VoiceDirs.IndexOf(Found.Name) < 0) then
          Unlisted.Add('styles\' + Found.Name);
      until not FindNext(Found);
    finally
      FindClose(Found);
    end;
end;

{ What is installed in place of each file: its hash from voices-installed.txt (when its size matches), else hashed, on a
  progress page when ShowProgress and there are models or many files to hash. Files installed as this setup has them are
  not even opened (ListedSize). A model is usually there as its .ort only (PrepareOrtModels): it is then the .onnx
  voices-installed.txt has, if ort-files.txt lists that .ort. A small file changed by hand since, to the same size, is taken for the recorded one:
  that is only what the pages say, as the setup always installs all the small files.
  Done once for an install folder: again when the folder page's choice changed it. }
procedure Scan(ShowProgress: Boolean);
var
  Manifest, Recorded, OrtList: TStringList;
  Hash: String;
  Pending: array of Integer;
  I, N, Size, Models: Integer;
  Page: TOutputProgressWizardPage;
begin
  if Scanned and (CompareText(ScannedPath, AppPath) = 0) then Exit;
  Scanned := True;
  ScannedPath := AppPath;
  VoicesInstalled := DetectVoices;
  for I := 0 to GetArrayLength(VoiceFiles) - 1 do begin
    VoiceFiles[I].Installed := '';
    VoiceFiles[I].InstalledSize := 0;
  end;
  Manifest := TStringList.Create;
  Recorded := TStringList.Create;
  OrtList := TStringList.Create;
  try
    LoadOrtList(OrtList);
    if FileExists(AppPath + '\' + ManifestName) then
      try
        Manifest.LoadFromFile(AppPath + '\' + ManifestName);
        Recorded.Assign(Manifest);
        Recorded.Sort;
        Recorded.Sorted := True;  { IndexOf is then quick: going through the lines here, for every file, takes seconds }
      except
        Log('Reading ' + ManifestName + ' failed: ' + GetExceptionMessage);
      end;
    N := 0;
    Models := 0;
    for I := 0 to GetArrayLength(VoiceFiles) - 1 do
      if ListedSize(InstalledPath(VoiceFiles[I].Dest), Size) then begin
        VoiceFiles[I].InstalledSize := Size;
        if Recorded.IndexOf(VoiceFiles[I].Hash + #9 + IntToStr(Size) + #9 + VoiceFiles[I].Dest) >= 0 then
          VoiceFiles[I].Installed := VoiceFiles[I].Hash
        else if VoiceFiles[I].Model then VoiceFiles[I].Installed := ManifestHash(Manifest, VoiceFiles[I].Dest, Size);
        if VoiceFiles[I].Installed = '' then begin
          SetArrayLength(Pending, N + 1);
          Pending[N] := I;
          N := N + 1;
          if VoiceFiles[I].Model then Models := Models + 1;
        end;
      end else if VoiceFiles[I].Model and OrtInstalled(OrtList, VoiceFiles[I].Dest) and
                  RecordedModel(Manifest, VoiceFiles[I].Dest, Hash, Size) then begin
        VoiceFiles[I].Installed := Hash;
        VoiceFiles[I].InstalledSize := Size;
      end;
  finally
    OrtList.Free;
    Recorded.Free;
    Manifest.Free;
  end;
  Page := nil;
  if ShowProgress and ((Models > 0) or (N > 100)) then begin
    Page := CreateOutputProgressPage('Checking the installed voices', 'Only the models that changed are downloaded again.');
    Page.Show;
  end;
  try
    for I := 0 to N - 1 do begin
      if (Page <> nil) and (VoiceFiles[Pending[I]].Model or (I mod 20 = 0)) then begin
        Page.SetText('Checking ' + VoiceFiles[Pending[I]].Dest + '...', IntToStr(I + 1) + ' of ' + IntToStr(N));
        Page.SetProgress(I, N);
      end;
      try
        VoiceFiles[Pending[I]].Installed := Lowercase(GetSHA256OfFile(InstalledPath(VoiceFiles[Pending[I]].Dest)));
      except
        Log('Hashing ' + VoiceFiles[Pending[I]].Dest + ' failed: ' + GetExceptionMessage);
        VoiceFiles[Pending[I]].Installed := '-';
      end;
    end;
  finally
    if Page <> nil then Page.Hide;
  end;
  FindUnlisted;
  { What was found, for the next setup (only if there is an install: a fresh one writes it as it installs). }
  if VoicesInstalled and (N > 0) then SaveManifest;
end;

function Changed(I: Integer): Boolean;
begin
  Result := CompareText(VoiceFiles[I].Installed, VoiceFiles[I].Hash) <> 0;
end;

function NeedsModel(I: Integer): Boolean;
begin
  Result := VoiceFiles[I].Model and (FullReinstall or Changed(I));
end;

{ A group as installed: 'new', 'unchanged' or 'changed (model, 3 voice files)'. }
function GroupStatus(Group: String): String;
var
  I, Models, Small: Integer;
  Any: Boolean;
begin
  Any := False;
  Models := 0;
  Small := 0;
  for I := 0 to GetArrayLength(VoiceFiles) - 1 do
    if VoiceFiles[I].Group = Group then begin
      if VoiceFiles[I].Installed <> '' then Any := True;
      if Changed(I) then
        if VoiceFiles[I].Model then Models := Models + 1 else Small := Small + 1;
    end;
  if not Any then Result := 'new'
  else if Models + Small = 0 then Result := 'unchanged'
  else begin
    Result := '';
    if Models = 1 then Result := 'model'
    else if Models > 1 then Result := IntToStr(Models) + ' model files';
    if (Models > 0) and (Small > 0) then Result := Result + ', ';
    if Small = 1 then Result := Result + '1 voice file'
    else if Small > 1 then Result := Result + IntToStr(Small) + ' voice files';
    Result := 'changed (' + Result + ')';
  end;
end;

function MB(Bytes: Int64): String;
begin
  Result := IntToStr((Bytes + 524288) div 1048576) + ' MB';
end;

{ The models to download (Full: all of them) and their size. }
procedure CountDownloads(Full: Boolean; var Count: Integer; var Bytes: Int64);
var
  I: Integer;
begin
  Count := 0;
  Bytes := 0;
  for I := 0 to GetArrayLength(VoiceFiles) - 1 do
    if VoiceFiles[I].Model and (Full or Changed(I)) then begin
      Count := Count + 1;
      Bytes := Bytes + VoiceFiles[I].Size;
    end;
end;

{ Each group as installed, and what is installed that this setup does not have. }
function StatusText(Space, NewLine: String): String;
var
  I: Integer;
begin
  Result := '';
  for I := 0 to VoiceGroups.Count - 1 do
    Result := Result + Space + VoiceGroups[I] + ': ' + GroupStatus(VoiceGroups[I]) + NewLine;
  if Unlisted.Count > 0 then begin
    Result := Result + NewLine + 'Installed, not in this setup:' + NewLine;
    for I := 0 to Unlisted.Count - 1 do Result := Result + Space + Unlisted[I] + NewLine;
  end;
end;

procedure ModeChanged(Sender: TObject);
begin
  RemoveOldBox.Enabled := ModePage.Values[0];
end;

{ The installed setup's uninstaller (unins000.exe in the install folder), as Windows' list of installed apps has it;
  '' when there is none (voices installed by install.ps1 alone). }
function UninstallerPath: String;
begin
  Result := '';
  if RegQueryStringValue(HKLM64, 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{' + '{#AppGuid}' + '}_is1',
                         'UninstallString', Result) then
    Result := RemoveQuotes(Result);
  if (Result <> '') and not FileExists(Result) then Result := '';
end;

{ The mode page's last choice (there only when there is an uninstaller). }
function WantsUninstall: Boolean;
begin
  Result := (UninstallChoice >= 0) and ModePage.Values[UninstallChoice];
end;

{ Starts the uninstaller (it asks before it removes anything, and has WoW closed first) and closes this setup. }
procedure StartUninstaller;
var
  Code: Integer;
begin
  if not Exec(UninstallerPath, '', '', SW_SHOW, ewNoWait, Code) then begin
    SuppressibleMsgBox('Could not start the uninstaller (' + SysErrorMessage(Code) + '). Uninstall "{#AppName}" from ' +
                       'Windows'' Settings, Apps instead.', mbError, MB_OK, IDOK);
    Exit;
  end;
  Uninstalling := True;
  WizardForm.Close;
end;

procedure CancelButtonClick(CurPageID: Integer; var Cancel, Confirm: Boolean);
begin
  if Uninstalling then Confirm := False;
end;

procedure CreateModePage;
var
  Choices: Boolean;
begin
  { After the folder page (shown on a first install only), as it is about what the chosen folder holds.
    Voices installed and voices in this setup: update, full reinstall, uninstall. Otherwise (an engine-only setup, or
    an install without voices) the page is there only to offer the uninstaller: install, uninstall. Without an
    uninstaller the folder can still be chosen, so the page is made with the first set of choices, and skipped
    (ShouldSkipPage) unless the chosen folder has voices (install.ps1's). }
  Choices := CanChoose or (UninstallerPath = '');
  if Choices then begin
    ModePage := CreateInputOptionPage(wpSelectDir, 'Voices installed already',
      'Update them, install them all again, or uninstall them?',
      'StyleTTS2 voices are installed on this PC already. The list below compares them with this setup''s.',
      True, False);
    ModePage.Add('Update: download only the models that changed or are new (recommended)');
    ModePage.Add('Full reinstall: remove every installed voice, then download all the models again');
  end else begin
    ModePage := CreateInputOptionPage(wpSelectDir, 'Installed already',
      'Install or update the voices, or uninstall?',
      'The StyleTTS2 voice engine is installed on this PC already.',
      True, False);
    ModePage.Add('Install / update voices (recommended)');
  end;
  UninstallChoice := -1;
  if UninstallerPath <> '' then
    UninstallChoice := ModePage.Add('Uninstall: remove the voices and their engine from this PC');
  ModePage.CheckListBox.Height := ScaleY(28 + 22 * (ModePage.CheckListBox.Items.Count - 1));
  ModePage.CheckListBox.OnClickCheck := @ModeChanged;
  RemoveOldBox := TNewCheckBox.Create(ModePage);
  RemoveOldBox.Parent := ModePage.Surface;
  RemoveOldBox.Left := ScaleX(16);
  RemoveOldBox.Top := ModePage.CheckListBox.Top + ModePage.CheckListBox.Height + ScaleY(2);
  RemoveOldBox.Width := ModePage.SurfaceWidth - ScaleX(16);
  RemoveOldBox.Height := ScaleY(17);
  RemoveOldBox.Caption := 'Also remove the installed voices this setup does not have';
  StatusMemo := TNewMemo.Create(ModePage);
  StatusMemo.Parent := ModePage.Surface;
  StatusMemo.Left := 0;
  StatusMemo.Top := RemoveOldBox.Top + RemoveOldBox.Height + ScaleY(8);
  StatusMemo.Width := ModePage.SurfaceWidth;
  StatusMemo.Height := ModePage.SurfaceHeight - StatusMemo.Top;
  StatusMemo.ReadOnly := True;
  StatusMemo.ScrollBars := ssVertical;
  { /MODE=full and /KEEPOLD=1 for a silent install; an update that removes what it does not have otherwise (but a
    placeholder build, with only the models beside it, keeps them). }
  if Choices then ModePage.Values[1] := CompareText(ExpandConstant('{param:Mode|update}'), 'full') = 0;
  ModePage.Values[0] := not (Choices and ModePage.Values[1]);
  RemoveOldBox.Checked := (ExpandConstant('{param:KeepOld|0}') <> '1') and ({#Placeholder} = 0);
  ModeChanged(nil);
end;

{ On the installing page, under the progress bar: where the model being installed comes from. }
procedure CreateSourceLabel;
begin
  SourceLabel := TNewStaticText.Create(WizardForm);
  SourceLabel.Parent := WizardForm.InstallingPage;
  SourceLabel.Left := WizardForm.ProgressGauge.Left;
  SourceLabel.Top := WizardForm.ProgressGauge.Top + WizardForm.ProgressGauge.Height + ScaleY(16);
  SourceLabel.Width := WizardForm.ProgressGauge.Width;
  SourceLabel.AutoSize := False;
  SourceLabel.Height := ScaleY(80);
  SourceLabel.WordWrap := True;
  SourceLabel.Caption := '';
end;

function InitializeSetup: Boolean;
begin
  VoiceGroups := TStringList.Create;
  VoiceDirs := TStringList.Create;
  SmallDests := TStringList.Create;
  Unlisted := TStringList.Create;
  AddVoiceFiles;
  Result := True;
end;

{ Whether a folder holds the old Spoken Players voicepack (its engine, spoken_voice.dll): its setup installs to
  C:\Program Files\Quest To Speech too, with an espeak-ng-data and a licenses folder and an uninstaller of its own, so
  the two must not share a folder (each would overwrite, and its uninstaller remove, the other's files). }
function OldVoicepackIn(Folder: String): Boolean;
begin
  Result := FileExists(AddBackslash(Folder) + 'spoken_voice.dll');
end;

procedure InitializeWizard;
var
  Previous: String;
begin
  { A setup installed the voices already: this one installs there too, whatever /DIR= says (the folder page is not
    shown), or the old folder's voices would be left behind, still on the disk and no longer in use. }
  Previous := PreviousPath;
  if (Previous <> '') and (CompareText(Previous, AppPath) <> 0) then begin
    Log('Installed already in ' + Previous + ': installing there, not in ' + AppPath);
    WizardForm.DirEdit.Text := Previous;
  end;
  { A first install, its folder not given: the default until v1.0.0 instead, if install.ps1 installed there (a setup's
    install is Previous), or if the old Spoken Players voicepack is in today's default (see OldVoicepackIn). }
  if (Previous = '') and (ExpandConstant('{param:DIR|}') = '') and
     (FileExists(ExpandConstant('{commonpf64}\{#OldAppDirName}\st2sapi.dll')) or OldVoicepackIn(AppPath)) then
    WizardForm.DirEdit.Text := ExpandConstant('{commonpf64}\{#OldAppDirName}');
  VoicesInstalled := DetectVoices;
  CreateModePage;
  CreateSourceLabel;
end;

{ On the mode page: where the voices are, and how to move them (a setup always installs where the last one did). }
function FolderNote: String;
begin
  Result := 'Install folder: ' + AppPath;
  if PreviousPath <> '' then
    Result := Result + #13#10 + 'To move the voices to another folder: uninstall them, then run this setup again.';
end;

function ShouldSkipPage(PageID: Integer): Boolean;
begin
  Result := (PageID = ModePage.ID) and not CanChoose and (UninstallChoice < 0);
end;

procedure CurPageChanged(CurPageID: Integer);
var
  Count, FullCount: Integer;
  Bytes, FullBytes: Int64;
begin
  if (CurPageID = ModePage.ID) and not CanChoose then begin
    RemoveOldBox.Visible := False;
    if VoicesInstalled then StatusMemo.Text := 'This setup holds no voices of its own: the installed voices are kept as they are.'
    else StatusMemo.Text := 'No voices are installed.';
    StatusMemo.Text := StatusMemo.Text + #13#10#13#10 + FolderNote;
  end else if CurPageID = ModePage.ID then begin
    Scan(False);
    CountDownloads(False, Count, Bytes);
    CountDownloads(True, FullCount, FullBytes);
    RemoveOldBox.Visible := Unlisted.Count > 0;
    StatusMemo.Text := 'Voice groups, compared with what is installed:' + #13#10 + StatusText('  ', #13#10) + #13#10 +
      'Update downloads ' + IntToStr(Count) + ' of the ' + IntToStr(FullCount) + ' models (' + MB(Bytes) +
      '); a full reinstall downloads them all (' + MB(FullBytes) + ').' + #13#10#13#10 + FolderNote;
  end else if (CurPageID = wpFinished) and ModelsFailed then
    WizardForm.FinishedLabel.Caption := 'Some voices are missing: their voice models could not be prepared.' + #13#10#13#10 +
      'Run this setup again to add them. It downloads only what is missing.';
end;

function CreateFileW(Name: String; Access, Share, Security, Disposition, Flags, Template: Cardinal): Integer;
  external 'CreateFileW@kernel32.dll stdcall';
function CloseHandle(Handle: Integer): Boolean;
  external 'CloseHandle@kernel32.dll stdcall';

{ Whether a program has the engine loaded (WoW, while it runs): Windows lets no one open a DLL for writing while it is
  loaded somewhere. Asked at once, of the file itself. }
function EngineInUse: Boolean;
var
  Handle: Integer;
begin
  Result := False;
  if not FileExists(AppPath + '\st2sapi.dll') then Exit;
  { GENERIC_WRITE, any sharing, OPEN_EXISTING }
  Handle := CreateFileW(AppPath + '\st2sapi.dll', $40000000, 7, 0, 3, 0, 0);
  if Handle = -1 then
    Result := DLLGetLastError <> 2  { not ERROR_FILE_NOT_FOUND: in use (or locked) }
  else
    CloseHandle(Handle);
end;

function EngineFree: Boolean;
begin
  Result := True;
  while EngineInUse do
    if SuppressibleMsgBox('Please close World of Warcraft first: it has the voices loaded (or another program ' +
                          'speaking with them does).', mbInformation, MB_OKCANCEL, IDCANCEL) = IDCANCEL then begin
      Result := False;
      Exit;
    end;
end;

{ Next on the welcome page, and on the folder page (a first install, where the folder may have changed): what is
  installed there, compared (hashing the models only when there is no record of them); Install: WoW closed. }
function NextButtonClick(CurPageID: Integer): Boolean;
begin
  Result := True;
  if (CurPageID = wpSelectDir) and OldVoicepackIn(AppPath) then begin
    SuppressibleMsgBox('The older Quest To Speech voicepack (Spoken Players voices) is installed in this folder. ' +
                       'Please choose another folder for these voices.', mbError, MB_OK, IDOK);
    Result := False;
  end
  else if (CurPageID = wpWelcome) or (CurPageID = wpSelectDir) then Scan(True)
  else if (CurPageID = ModePage.ID) and WantsUninstall then begin
    StartUninstaller;
    Result := False;
  end
  else if CurPageID = wpReady then Result := EngineFree;
end;

{ The Ready page: what happens to each group, and every file the setup downloads, by its whole address. }
function UpdateReadyMemo(Space, NewLine, MemoUserInfoInfo, MemoDirInfo, MemoTypeInfo, MemoComponentsInfo,
                         MemoGroupInfo, MemoTasksInfo: String): String;
var
  I: Integer;
  Downloads, Beside, Kept: String;
begin
  Scan(False);
  Result := 'Install folder:' + NewLine + Space + AppPath + NewLine + NewLine;
  if {#Placeholder} = 1 then
    Result := Result + 'TEST BUILD: the models'' source is a placeholder; only models in a voices folder beside this ' +
      'setup can be installed.' + NewLine + NewLine;
  if CanChoose then begin
    if FullReinstall then Result := Result + 'Full reinstall: every installed voice is removed first.' + NewLine + NewLine
    else Result := Result + 'Update: only the models that changed or are new are downloaded.' + NewLine + NewLine;
  end;
  if VoiceGroups.Count = 0 then
    Result := Result + 'This setup has no voices: it installs the engine only, and keeps the installed voices.' + NewLine + NewLine
  else begin
    Result := Result + 'Voice groups:' + NewLine;
    for I := 0 to VoiceGroups.Count - 1 do
      Result := Result + Space + VoiceGroups[I] + ': ' + GroupStatus(VoiceGroups[I]) + NewLine;
    Result := Result + NewLine;
  end;
  Downloads := '';
  Beside := '';
  Kept := '';
  for I := 0 to GetArrayLength(VoiceFiles) - 1 do
    if VoiceFiles[I].Model then begin
      if not NeedsModel(I) then Kept := Kept + Space + VoiceFiles[I].Dest + NewLine
      else if FileExists(BesidePath(I)) then Beside := Beside + Space + VoiceFiles[I].Path + NewLine
      { The group first: the addresses differ only at their end, past the page's edge. }
      else Downloads := Downloads + Space + VoiceFiles[I].Group + ':  ' + ModelUrl(I) + '  (' + MB(VoiceFiles[I].Size) + ')' + NewLine;
    end;
  if Downloads <> '' then
    Result := Result + 'Downloads, from Hugging Face (commit ' + Copy('{#Revision}', 1, 7) + '):' + NewLine + Downloads + NewLine;
  if Beside <> '' then
    Result := Result + 'From the voices folder beside this setup:' + NewLine + Beside + NewLine;
  if Kept <> '' then
    Result := Result + 'Installed already and unchanged, kept:' + NewLine + Kept + NewLine;
  if Unlisted.Count > 0 then begin
    if RemoveOld then Result := Result + 'Removed (not in this setup):' + NewLine
    else Result := Result + 'Kept (not in this setup):' + NewLine;
    for I := 0 to Unlisted.Count - 1 do Result := Result + Space + Unlisted[I] + NewLine;
  end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  if EngineFree then Result := ''
  else Result := 'World of Warcraft still has the voices loaded. Close it, then run this setup again.';
end;

{ The progress bar while the models are fetched: the bytes of all the models to get (in KB: over 2 GB of them), those
  already here counted whole. Setup uses the bar for its own files only, from empty again, once the models are in
  place (the models are no [Files] entries). }
var
  ModelsBytes, ModelsDone: Int64;

procedure ShowModelsProgress(Extra: Int64);
begin
  if ModelsBytes <= 0 then Exit;
  WizardForm.ProgressGauge.Min := 0;
  WizardForm.ProgressGauge.Max := ModelsBytes div 1024;
  WizardForm.ProgressGauge.Position := (ModelsDone + Extra) div 1024;
end;

{ While a model downloads: how far it is, under the progress bar, and the bar itself. }
function DownloadProgress(const Url, FileName: String; const Progress, ProgressMax: Int64): Boolean;
var
  Text: String;
begin
  ShowModelsProgress(Progress);
  Text := 'Downloading the ' + DownloadingName + ' model (' + DownloadingCount + '): ' + IntToStr(Progress div 1048576);
  if ProgressMax > 0 then Text := Text + ' of ' + IntToStr(ProgressMax div 1048576);
  SourceLabel.Caption := Text + ' MB' + #13#10 + Url;
  Result := True;
end;

function SetFileAttributes(FileName: String; Attributes: Cardinal): Boolean;
  external 'SetFileAttributesW@kernel32.dll stdcall';

{ DeleteFile, which leaves a read-only file where it is (models copied in from a read-only place are that). }
function DeleteAnyFile(FileName: String): Boolean;
begin
  if FileExists(FileName) then SetFileAttributes(FileName, $80);  { FILE_ATTRIBUTE_NORMAL }
  Result := DeleteFile(FileName);
end;

function MoveInto(From, Dest: String): Boolean;
begin
  ForceDirectories(ExtractFileDir(Dest));
  DeleteAnyFile(Dest);
  Result := RenameFile(From, Dest);
  if not Result then begin
    Result := FileCopy(From, Dest, False);
    if Result then DeleteFile(From);
  end;
end;

{ The Hub's download count (huggingface.co/docs/hub/models-download-stats): Hugging Face counts one download per request
  for the repository's top-level config.json and none for the models themselves, so a run that downloads a model asks
  for config.json once, after the first one (2026-12-16: it was asked for before, and once held everything up for 21 s
  with nothing to see). Runs that download nothing (all up to date, or every model from a voices folder beside
  the setup) are not counted, nor are placeholder builds. A failure is only logged. }
var
  DownloadCounted: Boolean;

procedure CountDownload;
begin
  if DownloadCounted or ({#Placeholder} = 1) then Exit;
  DownloadCounted := True;
  try
    DeleteFile(ExpandConstant('{tmp}\hub-config.json'));
    DownloadTemporaryFile('{#Source}/resolve/{#Revision}/config.json', 'hub-config.json', '', nil);
    Log('Counted on the Hub: config.json');
  except
    Log('Counting on the Hub failed (ignored): ' + GetExceptionMessage);
  end;
end;

{ One model into the downloads folder, checked against its SHA-256: there already from a setup that stopped, else from
  the voices folder beside the setup, else downloaded. A failed download is tried again, 5 times in all, waiting a
  little longer each time; then the player is asked whether to keep trying. False: they chose to stop. }
function StageModel(I: Integer): Boolean;
var
  Attempt: Integer;
  Done: Boolean;
  Staged, TempName, Error: String;
begin
  Result := True;
  Staged := StagePath(I);
  if HashOk(Staged, VoiceFiles[I].Hash) then begin
    Log('Downloaded already: ' + Staged);
    Exit;
  end;
  DeleteFile(Staged);
  ForceDirectories(ExtractFileDir(Staged));
  if FileExists(BesidePath(I)) then begin
    SourceLabel.Caption := 'Copying the ' + DownloadingName + ' model from the voices folder beside this setup:' + #13#10 + BesidePath(I);
    if FileCopy(BesidePath(I), Staged, False) and HashOk(Staged, VoiceFiles[I].Hash) then Exit;
    Log('Not the published file (or not readable), downloading instead: ' + BesidePath(I));
    DeleteFile(Staged);
  end;
  TempName := VoiceFiles[I].Path;
  StringChangeEx(TempName, '/', '_', True);
  Log('Downloading ' + ModelUrl(I));
  Attempt := 0;
  Done := False;
  while not Done do begin
    Attempt := Attempt + 1;
    DeleteFile(ExpandConstant('{tmp}\') + TempName);
    { Until DownloadProgress has something to say: a connection that is not answered takes Windows ~20 s to give up on. }
    SourceLabel.Caption := 'Connecting to Hugging Face for the ' + DownloadingName + ' model (' + DownloadingCount +
      '), this can take up to a minute...' + #13#10 + ModelUrl(I);
    try
      DownloadTemporaryFile(ModelUrl(I), TempName, VoiceFiles[I].Hash, @DownloadProgress);
      Done := True;
    except
      Error := GetExceptionMessage;
      Log('Downloading ' + VoiceFiles[I].Path + ', attempt ' + IntToStr(Attempt) + ', failed: ' + Error);
    end;
    if not Done then begin
      if Attempt < 5 then begin
        SourceLabel.Caption := 'Downloading the ' + DownloadingName + ' model failed: ' + Error + #13#10 +
          'Trying again in ' + IntToStr(Attempt * 2) + ' seconds (attempt ' + IntToStr(Attempt + 1) + ' of 5)...';
        Sleep(Attempt * 2000);
      end else begin
        if SuppressibleMsgBox('The ' + DownloadingName + ' model could not be downloaded, 5 times over:' + #13#10#13#10 +
             Error + #13#10#13#10 + 'Check your internet connection, then click Retry to keep trying, or Cancel ' +
             'to stop (nothing is changed; the models downloaded so far are kept for the next run of the setup).',
             mbError, MB_RETRYCANCEL, IDCANCEL) = IDCANCEL then begin
          Result := False;
          Exit;
        end;
        Attempt := 0;
      end;
    end;
  end;
  if not MoveInto(ExpandConstant('{tmp}\') + TempName, Staged) then RaiseException('Could not save ' + Staged);
  CountDownload;
end;

{ The engine's per-user cache of a model's optimised graph (%LOCALAPPDATA%\StyleTTS2 Voices\<model>.onnx.<key>.ort,
  ~200 MB): of no use once the model is replaced or gone (the engine would only make a new one beside it). }
procedure DeleteOrtCaches(Dest: String);
var
  Dir: String;
  Found: TFindRec;
begin
  Dir := ExpandConstant('{localappdata}\StyleTTS2 Voices\');
  if FindFirst(Dir + ExtractFileName(Dest) + '.*.ort', Found) then
    try
      repeat
        DeleteFile(Dir + Found.Name);
      until not FindNext(Found);
    finally
      FindClose(Found);
    end;
end;

{ Files in this setup's voice folders that it does not have (a speaker dropped since): gone. }
procedure RemoveStaleVoiceFiles;
var
  I: Integer;
  Found: TFindRec;
  Dir, Marker: String;
begin
  { A model of this setup without its marker here (models\<model>.interj): a marker left from before is removed, else
    the engine would treat the model as trained with the interjection table. }
  for I := 0 to GetArrayLength(VoiceFiles) - 1 do
    if VoiceFiles[I].Model and (CompareText(ExtractFileExt(VoiceFiles[I].Dest), '.onnx') = 0) then begin
      Marker := ChangeFileExt(VoiceFiles[I].Dest, '.interj');
      if (SmallDests.IndexOf(Marker) < 0) and FileExists(InstalledPath(Marker)) then begin
        Log('Removing ' + Marker + ' (not in this setup)');
        DeleteFile(InstalledPath(Marker));
      end;
    end;
  for I := 0 to VoiceDirs.Count - 1 do begin
    Dir := 'styles\' + VoiceDirs[I] + '\';
    if FindFirst(InstalledPath(Dir + '*'), Found) then
      try
        repeat
          if (Found.Attributes and FILE_ATTRIBUTE_DIRECTORY = 0) and (SmallDests.IndexOf(Dir + Found.Name) < 0) then begin
            Log('Removing ' + Dir + Found.Name + ' (not in this setup)');
            DeleteFile(InstalledPath(Dir + Found.Name));
          end;
        until not FindNext(Found);
      finally
        FindClose(Found);
      end;
  end;
end;

{ Every model needed (all of them for a full reinstall; else those not installed as published) into the downloads
  folder first; only then is anything installed changed: a stopped setup leaves the voices as they were. Then the old
  voices removed (all of them for a full reinstall), and the models moved into place, each recorded in
  voices-installed.txt. The small files follow as [Files] entries; ssPostInstall registers the voices. }
procedure InstallModels;
var
  Pending: array of Boolean;
  I, Count, Index: Integer;
  Found: TFindRec;
begin
  Scan(False);
  SetArrayLength(Pending, GetArrayLength(VoiceFiles));
  Count := 0;
  ModelsBytes := 0;
  ModelsDone := 0;
  for I := 0 to GetArrayLength(VoiceFiles) - 1 do begin
    Pending[I] := NeedsModel(I);
    if Pending[I] then begin
      Count := Count + 1;
      ModelsBytes := ModelsBytes + VoiceFiles[I].Size;
    end;
  end;
  ShowModelsProgress(0);
  Index := 0;
  for I := 0 to GetArrayLength(VoiceFiles) - 1 do
    if Pending[I] then begin
      Index := Index + 1;
      DownloadingName := VoiceFiles[I].Group;
      DownloadingCount := IntToStr(Index) + ' of ' + IntToStr(Count);
      WizardForm.StatusLabel.Caption := 'Getting the voice models (' + DownloadingCount + ')...';
      if not StageModel(I) then Abort;
      ModelsDone := ModelsDone + VoiceFiles[I].Size;
      ShowModelsProgress(0);
    end;

  WizardForm.StatusLabel.Caption := 'Putting the voice models in place...';
  SourceLabel.Caption := '';
  if FullReinstall then begin
    if FindFirst(AppPath + '\models\*.onnx', Found) then
      try
        repeat
          DeleteOrtCaches('models\' + Found.Name);
        until not FindNext(Found);
      finally
        FindClose(Found);
      end;
    DelTree(AppPath + '\models', True, True, True);
    DelTree(AppPath + '\styles', True, True, True);
    for I := 0 to GetArrayLength(VoiceFiles) - 1 do VoiceFiles[I].Installed := '';
    SaveManifest;
  end else if RemoveOld then
    for I := 0 to Unlisted.Count - 1 do begin
      Log('Removing ' + Unlisted[I] + ' (not in this setup)');
      if Copy(Unlisted[I], 1, 7) = 'models\' then begin
        DeleteOrtCaches(Unlisted[I]);
        DeleteAnyFile(InstalledPath(Unlisted[I]));
        DeleteFile(InstalledPath(ChangeFileExt(Unlisted[I], '.interj')));  { its marker, if any }
        DeleteAnyFile(InstalledPath(ChangeFileExt(Unlisted[I], '.ort')));     { and its .ort }
      end else
        DelTree(InstalledPath(Unlisted[I]), True, True, True);
    end;
  RemoveStaleVoiceFiles;
  for I := 0 to GetArrayLength(VoiceFiles) - 1 do
    if Pending[I] then begin
      DeleteOrtCaches(VoiceFiles[I].Dest);
      if CompareText(ExtractFileExt(VoiceFiles[I].Dest), '.onnx') = 0 then
        DeleteAnyFile(InstalledPath(ChangeFileExt(VoiceFiles[I].Dest, '.ort')));  { made from the old model: PrepareOrtModels makes it anew }
      if not MoveInto(StagePath(I), InstalledPath(VoiceFiles[I].Dest)) then
        RaiseException('Could not install ' + InstalledPath(VoiceFiles[I].Dest));
      VoiceFiles[I].Installed := VoiceFiles[I].Hash;
      VoiceFiles[I].InstalledSize := VoiceFiles[I].Size;
      SaveManifest;
    end;
  DelTree(AppPath + '\downloads', True, True, True);
end;

{ 2026-12-13 (engine 1.4.0): every cache file the engine made before (%LOCALAPPDATA%\StyleTTS2 Voices\<model>.onnx.<key>.ort,
  ~150 MB a model, in the profile of whoever runs the setup): the models now load from their own .ort files
  (PrepareOrtModels). The engine also deletes a model's caches, in the player's own profile, when it loads its .ort. }
procedure DeleteAllOrtCaches;
var
  Dir: String;
  Found: TFindRec;
begin
  Dir := ExpandConstant('{localappdata}\StyleTTS2 Voices\');
  if FindFirst(Dir + '*.onnx.*.ort', Found) then
    try
      repeat
        if DeleteFile(Dir + Found.Name) then Log('Removed the old engine cache ' + Found.Name);
      until not FindNext(Found);
    finally
      FindClose(Found);
    end;
end;

{ 2026-12-13 (engine 1.4.0): every model in onnxruntime's own format, models\<model>.ort, made here from models\<model>.onnx
  by the engine just installed (rundll32 st2sapi.dll,ConvertModel; ~0.7 s a front model on a PC, and it opens the file it
  made). The engine loads it with no per-user cache and no slow first load (Steam Deck in WoW: a voice ready in ~1.3 s,
  was ~6 s the first time). 2026-12-16: its .onnx is then deleted: both took ~4 GB. models\ort-files.txt lists the .ort
  files made, written after each, so that the next setup knows them (Scan) and downloads only the models that changed.
  A conversion that fails is tried 3 times, then the player is asked whether to keep trying. If not, the model goes
  altogether (its .onnx may be what is wrong; an install never has some models as .onnx), its voices are not registered,
  and neither is the version voice, so that the addon says to run the setup again, which downloads it again. Only a
  model that is not this setup's (someone's own) is left as it is. }
function ConvertModel(Onnx, Ort: String; var Size: Integer): Boolean;
var
  Attempt, Code: Integer;
begin
  Result := False;
  Attempt := 0;
  while not Result do begin
    Attempt := Attempt + 1;
    Code := -1;
    Result := Exec(ExpandConstant('{sys}\rundll32.exe'), '"' + AppPath + '\st2sapi.dll",ConvertModel "' + Onnx + '"',
                   AppPath, SW_HIDE, ewWaitUntilTerminated, Code) and (Code = 0) and ListedSize(Ort, Size);
    if Result then Exit;
    Log('Converting ' + Onnx + ', attempt ' + IntToStr(Attempt) + ', failed (exit code ' + IntToStr(Code) + '; the engine log says why)');
    if Attempt < 3 then Sleep(Attempt * 2000)
    else begin
      if SuppressibleMsgBox('The voice model ' + ExtractFileName(Onnx) + ' could not be prepared, 3 times over.' + #13#10#13#10 +
           'Check that the disk is not full and that your antivirus is not blocking the voice engine, then click Retry. ' +
           'Cancel finishes without the voices that use this model: run this setup again later to add them.',
           mbError, MB_RETRYCANCEL, IDCANCEL) = IDCANCEL then Exit;
      Attempt := 0;
    end;
  end;
end;

procedure PrepareOrtModels;
var
  Dir, Ort: String;
  Names, List: TStringList;
  Found: TFindRec;
  I, J, Size: Integer;
  Ours: Boolean;
begin
  Dir := AppPath + '\models\';
  DeleteFile(Dir + 'ort-stamp.txt');  { of 1.4.0's test builds }
  Names := TStringList.Create;
  List := TStringList.Create;
  try
    LoadOrtList(List);
    if List.Count = 0 then List.Add(OrtFormat);
    if FindFirst(Dir + '*.ort.tmp', Found) then  { a stopped conversion's }
      try
        repeat
          DeleteFile(Dir + Found.Name);
        until not FindNext(Found);
      finally
        FindClose(Found);
      end;
    if FindFirst(Dir + '*.onnx', Found) then
      try
        repeat
          Names.Add(Found.Name);
        until not FindNext(Found);
      finally
        FindClose(Found);
      end;
    for I := 0 to Names.Count - 1 do begin
      WizardForm.StatusLabel.Caption := 'Preparing the voice models for quick loading (' + IntToStr(I + 1) + ' of ' +
        IntToStr(Names.Count) + ')...';
      WizardForm.FilenameLabel.Caption := Names[I];
      Ort := ChangeFileExt(Names[I], '.ort');
      DeleteAnyFile(Dir + Ort);  { of an older model or engine }
      for J := List.Count - 1 downto 1 do
        if CompareText(Copy(List[J], Pos(#9, List[J]) + 1, Length(List[J])), Ort) = 0 then List.Delete(J);
      if ConvertModel(Dir + Names[I], Dir + Ort, Size) then begin
        List.Add(IntToStr(Size) + #9 + Ort);
        List.SaveToFile(AppPath + '\' + OrtListName);
        if DeleteAnyFile(Dir + Names[I]) then Log('Made models\' + Ort + ', removed ' + Names[I])
        else Log('Made models\' + Ort + ', but could not remove ' + Names[I]);
      end else begin
        DeleteAnyFile(Dir + Ort);
        Ours := False;
        for J := 0 to GetArrayLength(VoiceFiles) - 1 do
          if VoiceFiles[J].Model and (CompareText(VoiceFiles[J].Dest, 'models\' + Names[I]) = 0) then Ours := True;
        Log('Could not make models\' + Ort);
        if Ours then begin
          ModelsFailed := True;
          DeleteAnyFile(Dir + Names[I]);
          Log('Removed ' + Names[I] + ': the next setup run downloads it again');
        end;
      end;
    end;
    { The models removed since. }
    for J := List.Count - 1 downto 1 do
      if not FileExists(Dir + Copy(List[J], Pos(#9, List[J]) + 1, Length(List[J]))) then List.Delete(J);
    List.SaveToFile(AppPath + '\' + OrtListName);
    WizardForm.FilenameLabel.Caption := '';
  finally
    List.Free;
    Names.Free;
  end;
end;

{ Certificates, with Windows' crypt32 (Wine has it too; certutil is a stub there). Handles are pointers: this setup
  is a 32-bit program, so a Cardinal holds one. }
const
  CERT_ENCODING = $10001;               { X509_ASN_ENCODING or PKCS_7_ASN_ENCODING }
  CERT_STORE_PROV_SYSTEM_W = 10;
  CERT_SYSTEM_STORE_CURRENT_USER = $10000;
  CERT_SYSTEM_STORE_LOCAL_MACHINE = $20000;
  CERT_STORE_ADD_REPLACE_EXISTING = 3;
  CERT_FIND_EXISTING = $D0000;
  CERT_FIND_SUBJECT_STR_W = $80007;
  { install.ps1's own certificate, made for a dev install (its $CertSubject, without "CN="). }
  DEV_CERT_SUBJECT = 'StyleTTS2 Voices test engine (local, this PC only)';

function CertOpenStore(Provider, Encoding, CryptProv, Flags: Cardinal; StoreName: String): Cardinal;
  external 'CertOpenStore@crypt32.dll stdcall';
function CertCloseStore(Store, Flags: Cardinal): Boolean;
  external 'CertCloseStore@crypt32.dll stdcall';
function CertCreateCertificateContext(Encoding: Cardinal; Data: AnsiString; Size: Cardinal): Cardinal;
  external 'CertCreateCertificateContext@crypt32.dll stdcall';
function CertFreeCertificateContext(Cert: Cardinal): Boolean;
  external 'CertFreeCertificateContext@crypt32.dll stdcall';
function CertAddCertificateContextToStore(Store, Cert, Disposition, StoreCert: Cardinal): Boolean;
  external 'CertAddCertificateContextToStore@crypt32.dll stdcall';
function CertFindExisting(Store, Encoding, FindFlags, FindType, Cert, Previous: Cardinal): Cardinal;
  external 'CertFindCertificateInStore@crypt32.dll stdcall';
function CertFindBySubject(Store, Encoding, FindFlags, FindType: Cardinal; Subject: String; Previous: Cardinal): Cardinal;
  external 'CertFindCertificateInStore@crypt32.dll stdcall';
function CertDeleteCertificateFromStore(Cert: Cardinal): Boolean;
  external 'CertDeleteCertificateFromStore@crypt32.dll stdcall';

function OpenCertStore(Location: Cardinal; Name: String): Cardinal;
begin
  Result := CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, Location, Name);
  if Result = 0 then Log('Could not open the certificate store ' + Name + ' (' + SysErrorMessage(DLLGetLastError) + ')');
end;

{ engine.cer (DER), as a certificate context; 0 if it cannot be read. }
function LoadCertificate(FileName: String): Cardinal;
var
  Data: AnsiString;
begin
  Result := 0;
  if not LoadStringFromFile(FileName, Data) or (Length(Data) = 0) then Exit;
  Result := CertCreateCertificateContext(CERT_ENCODING, Data, Length(Data));
  if Result = 0 then Log('Not a certificate: ' + FileName + ' (' + SysErrorMessage(DLLGetLastError) + ')');
end;

{ Deletes every copy of Cert (a context) from a store. }
procedure DeleteCertificate(Location: Cardinal; StoreName: String; Cert: Cardinal);
var
  Store, Found: Cardinal;
begin
  Store := OpenCertStore(Location, StoreName);
  if Store = 0 then Exit;
  repeat
    Found := CertFindExisting(Store, CERT_ENCODING, 0, CERT_FIND_EXISTING, Cert, 0);
    if Found <> 0 then begin
      Log('Removing the engine certificate from ' + StoreName);
      if not CertDeleteCertificateFromStore(Found) then Found := 0;  { (it frees Found either way) }
    end;
  until Found = 0;
  CertCloseStore(Store, 0);
end;

{ Deletes install.ps1's dev certificates (by subject) from a store. }
procedure DeleteDevCertificates(Location: Cardinal; StoreName: String);
var
  Store, Found: Cardinal;
begin
  Store := OpenCertStore(Location, StoreName);
  if Store = 0 then Exit;
  repeat
    Found := CertFindBySubject(Store, CERT_ENCODING, 0, CERT_FIND_SUBJECT_STR_W, DEV_CERT_SUBJECT, 0);
    if Found <> 0 then begin
      Log('Removing a dev engine certificate from ' + StoreName);
      if not CertDeleteCertificateFromStore(Found) then Found := 0;
    end;
  until Found = 0;
  CertCloseStore(Store, 0);
end;

procedure DeleteAllDevCertificates;
begin
  DeleteDevCertificates(CERT_SYSTEM_STORE_LOCAL_MACHINE, 'Root');
  DeleteDevCertificates(CERT_SYSTEM_STORE_LOCAL_MACHINE, 'TrustedPublisher');
  DeleteDevCertificates(CERT_SYSTEM_STORE_CURRENT_USER, 'My');
end;

{ Adds Cert (a context) to a local machine store; False if it could not. }
function AddCertificate(StoreName: String; Cert: Cardinal): Boolean;
var
  Store: Cardinal;
begin
  Store := OpenCertStore(CERT_SYSTEM_STORE_LOCAL_MACHINE, StoreName);
  Result := Store <> 0;
  if not Result then Exit;
  Result := CertAddCertificateContextToStore(Store, Cert, CERT_STORE_ADD_REPLACE_EXISTING, 0);
  if Result then Log('Trusted the engine certificate (' + StoreName + ')')
  else Log('Could not add the engine certificate to ' + StoreName + ' (' + SysErrorMessage(DLLGetLastError) + ')');
  CertCloseStore(Store, 0);
end;

{ WoW only loads signed voice engines. A release's is signed with a Certum certificate, which Windows trusts as it is,
  and has no engine.cer. A test build (and every release up to v1.3.1) has one: the PC trusts that certificate (Trusted
  Root and Trusted Publishers). It was made for that build only and its private key deleted in the build
  (tools\Sign-Release.ps1), so nothing else can ever be signed with it. }
function TrustEngineCertificate: Boolean;
var
  Cert: Cardinal;
begin
  Result := False;
  Cert := LoadCertificate(AppPath + '\engine.cer');
  if Cert = 0 then Exit;
  Result := AddCertificate('Root', Cert) and AddCertificate('TrustedPublisher', Cert);
  CertFreeCertificateContext(Cert);
end;

procedure UntrustEngineCertificate;
var
  Cert: Cardinal;
begin
  Cert := LoadCertificate(AppPath + '\engine.cer');
  if Cert = 0 then Exit;
  DeleteCertificate(CERT_SYSTEM_STORE_LOCAL_MACHINE, 'Root', Cert);
  DeleteCertificate(CERT_SYSTEM_STORE_LOCAL_MACHINE, 'TrustedPublisher', Cert);
  CertFreeCertificateContext(Cert);
end;

{ Every QuestToSpeech_st2_ voice and the engine's COM class. }
procedure RemoveVoiceTokens;
var
  Names: TArrayOfString;
  I: Integer;
begin
  if RegGetSubkeyNames(HKLM64, '{#Tokens}', Names) then
    for I := 0 to GetArrayLength(Names) - 1 do
      if CompareText(Copy(Names[I], 1, Length('{#TokenPrefix}')), '{#TokenPrefix}') = 0 then
        RegDeleteKeyIncludingSubkeys(HKLM64, '{#Tokens}\' + Names[I]);
  RegDeleteKeyIncludingSubkeys(HKLM64, 'SOFTWARE\Classes\CLSID\{#Clsid}');
end;

{ A voice folder's name as install.ps1 shows it: american_deep_female -> American Deep Female. }
function PrettyName(Folder: String): String;
var
  I: Integer;
  Start: Boolean;
begin
  Result := Lowercase(Folder);
  StringChangeEx(Result, '_', ' ', True);
  Start := True;
  for I := 1 to Length(Result) do begin
    if Start then Result[I] := Uppercase(Result[I])[1];
    Start := Result[I] = ' ';
  end;
end;

{ The first line of a small text file (model.txt, espeak.txt), trimmed; Default if there is none. }
function FirstLine(FileName, Default: String): String;
var
  Data: AnsiString;
  I: Integer;
begin
  Result := Default;
  if not LoadStringFromFile(FileName, Data) then Exit;
  if Copy(Data, 1, 3) = #$EF#$BB#$BF then Delete(Data, 1, 3);  { a UTF-8 BOM }
  I := Pos(#10, Data);
  if I > 0 then Data := Copy(Data, 1, I - 1);
  Data := Trim(Data);
  if Data <> '' then Result := String(Data);
end;

{ One Windows voice, the token {#TokenPrefix}<Token> named Name, speaking with the styles\<voice> folder Voice, with the
  values install.ps1 writes (README: "Voice token values"). }
procedure RegisterVoiceAs(Token, Name, Voice: String; MaxModels, IdleMinutes: Integer);
var
  Key, StyleDir, Model, ModelPath, Gender: String;
begin
  Key := '{#Tokens}\{#TokenPrefix}' + Token;
  StyleDir := AppPath + '\styles\' + Voice;
  { A voice's own model (models\<model>.onnx; model.txt names a shared accent-group one) wins over model.onnx. }
  Model := FirstLine(StyleDir + '\model.txt', Voice);
  ModelPath := AppPath + '\models\' + Model + '.onnx';
  if not FileExists(ModelPath) and not FileExists(AppPath + '\models\' + Model + '.front.onnx') and
     not FileExists(AppPath + '\models\' + Model + '.front.ort') and not FileExists(AppPath + '\models\' + Model + '.ort') then
    ModelPath := AppPath + '\model.onnx';
  if Copy(Voice, Length(Voice) - 6, 7) = '_female' then Gender := 'Female' else Gender := 'Male';
  RegWriteStringValue(HKLM64, Key, '', Name);
  RegWriteStringValue(HKLM64, Key, '409', Name);
  RegWriteStringValue(HKLM64, Key, 'CLSID', '{#Clsid}');
  RegWriteStringValue(HKLM64, Key, 'ModelPath', ModelPath);
  RegWriteStringValue(HKLM64, Key, 'EspeakVoice', FirstLine(StyleDir + '\espeak.txt', 'en-us'));
  RegWriteStringValue(HKLM64, Key, 'StyleDir', StyleDir);
  RegWriteStringValue(HKLM64, Key, 'DataDir', AppPath);
  RegWriteDWordValue(HKLM64, Key, 'Threads', 0);
  RegWriteDWordValue(HKLM64, Key, 'ShoutBlend', 20);  // 2026-11-30: 50 made quest text jump between two voices on every '!' sentence; owner: 20 'MUCH better'
  RegWriteDWordValue(HKLM64, Key, 'ShoutStrong', 80);  // 2026-12-05: clear shouts get 80 (graded; owner's blind test 14 of 24)
  RegWriteDWordValue(HKLM64, Key, 'LivelyBlend', 50);  // 2026-12-05: half the lively style in the calm one (owner's blind test 11 of 23)
  if MaxModels >= 0 then RegWriteDWordValue(HKLM64, Key, 'MaxModels', MaxModels);
  RegWriteDWordValue(HKLM64, Key, 'IdleMinutes', IdleMinutes);
  RegWriteStringValue(HKLM64, Key + '\Attributes', 'Name', Name);
  RegWriteStringValue(HKLM64, Key + '\Attributes', 'Gender', Gender);
  RegWriteStringValue(HKLM64, Key + '\Attributes', 'Age', 'Adult');
  RegWriteStringValue(HKLM64, Key + '\Attributes', 'Language', '409');
  RegWriteStringValue(HKLM64, Key + '\Attributes', 'Vendor', 'StyleTTS2 test');
  Log('Registered ' + Name + ' (' + ModelPath + ')');
end;

{ The Windows voice for a styles\<voice> folder: StyleTTS2 <Voice>. }
procedure RegisterVoice(Voice: String; MaxModels, IdleMinutes: Integer);
begin
  RegisterVoiceAs(Voice, 'StyleTTS2 ' + PrettyName(Voice), Voice, MaxModels, IdleMinutes);
end;

{ What install.ps1 -Register did: trusts engine.cer if there is one, registers the engine's COM class and one Windows voice per
  styles\<voice> folder (all removed first, so after an update they match the folders exactly).
  /MAXMODELS=n and /IDLEMINUTES=n on the setup's command line set those values (default: the engine's auto, and 15). }
{ Whether a voice's model is there: whole, or both files of the streaming pair. }
function HasModel(Voice: String): Boolean;
var
  Base: String;
begin
  Base := AppPath + '\models\' + FirstLine(AppPath + '\styles\' + Voice + '\model.txt', Voice);
  Result := FileExists(Base + '.ort') or FileExists(Base + '.onnx') or
    ((FileExists(Base + '.front.ort') or FileExists(Base + '.front.onnx')) and
     (FileExists(Base + '.gen.ort') or FileExists(Base + '.gen.onnx'))) or FileExists(AppPath + '\model.onnx');
end;

procedure RegisterVoices;
var
  MaxModels, IdleMinutes, Count: Integer;
  Found: TFindRec;
  First: String;
begin
  WizardForm.StatusLabel.Caption := 'Registering the voices with Windows...';
  MaxModels := StrToIntDef(ExpandConstant('{param:MaxModels|-1}'), -1);
  IdleMinutes := StrToIntDef(ExpandConstant('{param:IdleMinutes|15}'), 15);
  RemoveVoiceTokens;
  DeleteAllDevCertificates;
#ifdef Unsigned
  SuppressibleMsgBox('This setup was built from an unsigned engine, which World of Warcraft will not load. The ' +
                     'voices were not registered.', mbError, MB_OK, IDOK);
  Exit;
#endif
  { Registered all the same: under Wine, whose crypt32 may not keep it, wine/install.sh trusts it after this setup. }
  if FileExists(AppPath + '\engine.cer') and not TrustEngineCertificate then
    SuppressibleMsgBox('Could not trust the voice engine''s certificate (engine.cer), so World of Warcraft may ' +
                       'not load it: run this setup again.', mbError, MB_OK, IDOK);
  RegWriteStringValue(HKLM64, 'SOFTWARE\Classes\CLSID\{#Clsid}', '', 'StyleTTS2 SAPI engine');
  RegWriteStringValue(HKLM64, 'SOFTWARE\Classes\CLSID\{#Clsid}\InprocServer32', '', AppPath + '\st2sapi.dll');
  RegWriteStringValue(HKLM64, 'SOFTWARE\Classes\CLSID\{#Clsid}\InprocServer32', 'ThreadingModel', 'Both');
  Count := 0;
  if FindFirst(AppPath + '\styles\*', Found) then
    try
      repeat
        if (Found.Attributes and FILE_ATTRIBUTE_DIRECTORY <> 0) and (Found.Name <> '.') and (Found.Name <> '..') and
           not HasModel(Found.Name) then
          Log('Not registered, its model is not there: ' + Found.Name)
        else if (Found.Attributes and FILE_ATTRIBUTE_DIRECTORY <> 0) and (Found.Name <> '.') and (Found.Name <> '..') then begin
          RegisterVoice(Found.Name, MaxModels, IdleMinutes);
          if Count = 0 then First := Found.Name;
          Count := Count + 1;
        end;
      until not FindNext(Found);
    finally
      FindClose(Found);
    end;
  Log(IntToStr(Count) + ' voices registered');
  { The voices' version and the engine's as one more voice, "Quest To Speech StyleTTS2 Voices <version> Engine
    <setup version>": WoW tells addons only the voices' names, and the addon tells older voices and an older engine
    by it (2026-12-04: the engine's version added, the version lock). It speaks as the first voice, should anyone pick it. (Not
    the old voicepack's "Quest To Speech Voices <version>": the two install side by side.) }
  if (Count > 0) and not ModelsFailed then
    RegisterVoiceAs('version', '{#AppName} {#VoicesVersion} Engine {#Version}', First, MaxModels, IdleMinutes);
  if Count = 0 then
    SuppressibleMsgBox('The voice engine is installed, but no voices are: run this setup again.', mbError, MB_OK, IDOK);
end;

{ 20 when some models could not be prepared (PrepareOrtModels): for whoever runs the setup silently. }
function GetCustomSetupExitCode: Integer;
begin
  if ModelsFailed then Result := 20 else Result := 0;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  I: Integer;
begin
  if CurStep = ssInstall then begin
    { The installed engine's own certificate, if it has one, is no longer trusted, and its engine.cer goes: this build
      brings its own (which RegisterVoices then trusts) or, signed with Certum's, none. }
    UntrustEngineCertificate;
    DeleteFile(AppPath + '\engine.cer');
    InstallModels;
  end
  else if CurStep = ssPostInstall then begin
    SourceLabel.Caption := '';
    for I := 0 to GetArrayLength(VoiceFiles) - 1 do
      if not VoiceFiles[I].Model then begin
        VoiceFiles[I].Installed := VoiceFiles[I].Hash;
        VoiceFiles[I].InstalledSize := VoiceFiles[I].Size;
      end;
    SaveManifest;
    PrepareOrtModels;
    DeleteAllOrtCaches;
    RegisterVoices;
  end;
end;

function InitializeUninstall: Boolean;
begin
  Result := EngineFree;
end;

{ Before the files go (engine.cer is needed to find the certificate): the voices, the engine's COM class and the
  certificates it trusted. }
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep <> usUninstall then Exit;
  RemoveVoiceTokens;
  UntrustEngineCertificate;
  DeleteAllDevCertificates;
end;
