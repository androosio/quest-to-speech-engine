<#
Installs (or removes) the StyleTTS2 SAPI voices for testing. Run from an ADMIN PowerShell with WoW closed:

  Set-ExecutionPolicy -Scope Process -ExecutionPolicy Bypass -Force
  & "C:\Users\you\st2sapi_build\install.ps1"            # install / update
  & "C:\Users\you\st2sapi_build\install.ps1" -Test      # time StyleTTS2 voices vs the Spoken Players human female
  & "C:\Users\you\st2sapi_build\install.ps1" -Remove    # unregister and delete

Copies out\ (or, from a release zip, the folder this script is in: engine DLL, onnxruntime, espeak-ng, model.onnx,
models\<model>.onnx, styles\<model>\) to C:\Program Files\Quest To Speech (see -App),
registers the COM engine and one SAPI voice per styles\<model> folder (styles\<model>\model.txt = a shared group model): "StyleTTS2 <Model>" (token
QuestToSpeech_st2_<model>), and, from voices-version.txt beside the voices (the setup installs one; tools/voices-info.py
writes installer/voices-version.txt), one more: "Quest To Speech StyleTTS2 Voices <version> Engine <engine version>" (token
QuestToSpeech_st2_version), by which the addon tells older voices. The Spoken Players voices are not touched. Speakers are chosen by the addon's "{sp:N}"
code, as with Spoken Players. Engine log: %LOCALAPPDATA%\StyleTTS2 Voices\st2sapi.log.

The setup (installer/QuestToSpeechVoices.iss) no longer runs this script: it does what -Register does in its own code,
so it needs no PowerShell and also installs under Wine. Keep the two in step (the token values, the certificate stores).
-Register and -Unregister still work by hand:
  install.ps1 -Register    # no copying: trust engine.cer (a test build's), check the signatures, register the engine and
                           # one voice per styles\<model> folder already in -App (all voices removed first, so the
                           # tokens always match the folders)
  install.ps1 -Unregister  # its uninstaller: the voices, the engine's COM class and the certificates, files kept
Without the setup (README, "Installing without the setup"), from the unzipped QuestToSpeechEngine.zip or a build:
  install.ps1 -Download    # no admin: the voices from Hugging Face into models\ and styles\ beside the engine, each file
                           # checked by its SHA-256 in voices-list\voices-info.txt (installer\ in a checkout); files
                           # already there and matching are kept, so it carries on where a stopped run left off
  install.ps1 -LocalCert   # admin: install them, signing the engine's DLLs with a certificate made on this PC (its
                           # private key deleted straight after) instead of keeping the release's signatures
-App is the install folder (default: where the setup installed the voices, if it did and another folder was chosen
there; else C:\Program Files\StyleTTS2 Voices, the default until v1.0.0, if the engine is there or the old Spoken
Players voicepack is in today's default; else C:\Program Files\Quest To Speech); -LogFile records the run (a transcript).
#>
# -MaxModels: models the engine keeps loaded at once in a process (least recently used unloaded first; 0 = unlimited).
#   Default (-1, not written to the tokens): auto, a tenth of the PC's RAM / ~200 MB per model, at least 2 (16 GB -> 8).
# -DirectPlayback (default 1 since 2026-12-01, owner; -DirectPlayback 0 turns it off): in WoW the engine plays its own 24 kHz audio on the default Windows output and gives WoW silence
#   of the same length (WoW asks SAPI for 16 kHz, which caps voices at 8 kHz). WoW's master volume/mute and sound device don't apply.
# -ShoutStrong (default 80, 2026-12-05): the shout style share for a clear shout ('Run!', 'RUN!', '!!'); other '!' sentences get -ShoutBlend.
# -LivelyBlend (default 50, 2026-12-05): how much of each voice's lively style is mixed into its calm one (lively.txt per voice overrides).
# -IdleMinutes: unload a model unused for this long (0 = never). Each loaded c5 model is ~195 MB in WoW; a reload ~0.55 s.
param([switch]$Remove, [switch]$Test, [switch]$Child, [int]$Threads = 0, [int]$ShoutBlend = 20, [int]$ShoutStrong = 80, [int]$LivelyBlend = 50, [int]$MaxModels = -1, [int]$IdleMinutes = 15, [int]$DirectPlayback = 1,
      [switch]$Register, [switch]$Unregister, [string]$App, [string]$LogFile, [switch]$Download, [switch]$LocalCert)
$ErrorActionPreference = 'Stop'
if ($LocalCert -and $Register) { throw '-LocalCert signs while copying the engine: not with -Register (that one keeps its signatures)' }
# The install folder: the setup's, as its uninstall entry has it (the player may have chosen another folder there; its
# AppGuid is in installer/common.iss), so this script and the setup still find each other's install.
if (-not $App) {
    $setup = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\{D437CA1B-0875-4AA4-B32C-EB24E62D3A51}_is1' -ErrorAction SilentlyContinue
    $App = if ($setup -and $setup.'Inno Setup: App Path') { $setup.'Inno Setup: App Path'.TrimEnd('\') } else { 'C:\Program Files\Quest To Speech' }
    # As the setup's InitializeWizard: the default until v1.0.0 where the engine already is, or where the old Spoken
    # Players voicepack (spoken_voice.dll) has today's default.
    $old = 'C:\Program Files\StyleTTS2 Voices'
    if (-not ($setup -and $setup.'Inno Setup: App Path') -and ((Test-Path "$old\st2sapi.dll") -or (Test-Path "$App\spoken_voice.dll"))) { $App = $old }
}
# Started from a PowerShell 7 window, Windows PowerShell inherits its module path, loads the wrong security module and
# has no Cert: drive: its own modules only.
if ($PSVersionTable.PSVersion.Major -le 5) { $env:PSModulePath = "$PSHOME\Modules;$env:ProgramFiles\WindowsPowerShell\Modules" }
# Run by the setup (-LogFile): the error goes in the log and the exit code is 1; run by hand, errors show as usual.
if ($LogFile) { Start-Transcript -Path $LogFile -Force | Out-Null }
trap { if ($LogFile) { Write-Host "ERROR: $_"; Stop-Transcript | Out-Null; exit 1 } else { break } }
$Clsid  = '{6B0E7E21-5C3F-4D8A-9F0B-2A4C1E9D7B31}'  # the setup's uninstaller has a copy (installer/common.iss)
# A dev build is in out\ beside this script; a release zip has the engine beside it; -Register: already in -App.
$Src    = if ($Register) { $App } elseif (Test-Path (Join-Path $PSScriptRoot 'out\st2sapi.dll')) { Join-Path $PSScriptRoot 'out' } else { $PSScriptRoot }
$Tokens = 'HKLM:\SOFTWARE\Microsoft\Speech\Voices\Tokens'
$ClsKey = "HKLM:\SOFTWARE\Classes\CLSID\$Clsid"

function Pretty($m) { (Get-Culture).TextInfo.ToTitleCase(($m -replace '_', ' ')) }

if ($Download) {
    # The voices the setup would install, into $Src in this script's layout (models\, styles\<voice>\), from the list
    # the setup is built from: voices-list\ in the release zip, installer\ in a checkout. As Build-Installer.ps1 maps
    # them: <group>/<model>.onnx and .interj -> models\, <group>/styles/<voice>/<file> -> styles\<voice>\<file>.
    $list = Join-Path $PSScriptRoot 'voices-list'
    if (-not (Test-Path (Join-Path $list 'voices-info.txt'))) { $list = Join-Path $PSScriptRoot 'installer' }
    $info = Join-Path $list 'voices-info.txt'
    if (-not (Test-Path $info)) { throw "no voices-list\voices-info.txt beside this script (it comes in QuestToSpeechEngine.zip)" }
    # The repository and commit the list was read from (its header: "hf <repo> at <commit>"), else voices-source.json's.
    $header = Select-String -Path $info -Pattern '\bhf (\S+) at ([0-9a-f]{40})\b' | Select-Object -First 1
    if ($header) {
        $repo, $rev = $header.Matches[0].Groups[1].Value, $header.Matches[0].Groups[2].Value
    } else {
        $source = Get-Content (Join-Path $list 'voices-source.json') -Raw | ConvertFrom-Json
        $repo = $source.repo; $rev = if ($source.revision) { $source.revision } else { 'main' }
    }
    $files = @(foreach ($line in Get-Content $info) {
        if ($line -match '^\s*(#|$)') { continue }
        $hash, $size, $path = $line.Trim() -split '\s+', 3
        $p = $path -split '/'
        if ($p.Count -eq 2 -and ($p[1] -like '*.onnx' -or $p[1] -like '*.interj')) { $dest = "models\$($p[1])" }
        elseif ($p.Count -eq 4 -and $p[1] -eq 'styles') { $dest = "styles\$($p[2])\$($p[3])" }
        else { throw "voices-info.txt: not <group>/<model>.onnx, .interj or <group>/styles/<voice>/<file>: $path" }
        [pscustomobject]@{ Hash = $hash.ToLower(); Size = [long]$size; Path = $path; Dest = $dest }
    })
    if (-not $files) { throw "$info lists no files" }
    $total = ($files | Measure-Object Size -Sum).Sum
    Write-Host ("{0} files ({1:N2} GB) from https://huggingface.co/{2} at {3}, into {4}" -f $files.Count, ($total / 1GB), $repo, $rev.Substring(0, [Math]::Min(7, $rev.Length)), $Src)
    [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
    $web = New-Object Net.WebClient
    $got = 0; $kept = 0; $n = 0
    foreach ($f in $files) {
        $n++
        $to = Join-Path $Src $f.Dest
        if ((Test-Path -LiteralPath $to) -and (Get-Item -LiteralPath $to).Length -eq $f.Size -and
            (Get-FileHash -LiteralPath $to -Algorithm SHA256).Hash.ToLower() -eq $f.Hash) { $kept++; continue }
        New-Item -ItemType Directory -Force (Split-Path $to) | Out-Null
        $url = "https://huggingface.co/$repo/resolve/$rev/$($f.Path)"
        if ($f.Size -ge 10MB) { Write-Host ("  [{0}/{1}] {2} ({3:N0} MB)" -f $n, $files.Count, $f.Path, ($f.Size / 1MB)) }
        for ($try = 1; ; $try++) {
            try {
                $web.DownloadFile($url, "$to.part")
                $sha = (Get-FileHash -LiteralPath "$to.part" -Algorithm SHA256).Hash.ToLower()
                if ($sha -ne $f.Hash) { throw "its SHA-256 is $sha, the list has $($f.Hash)" }
                Move-Item -LiteralPath "$to.part" $to -Force
                break
            } catch {
                Remove-Item -LiteralPath "$to.part" -ErrorAction SilentlyContinue
                if ($try -ge 3) { throw "$url failed 3 times: $($_.Exception.Message)" }
                Write-Warning "$($f.Path): $($_.Exception.Message) (trying again)"
                Start-Sleep -Seconds (5 * $try)
            }
        }
        $got++
    }
    # The voices' version beside them, as the setup installs it: the version voice, by which the addon tells older voices.
    Copy-Item (Join-Path $list 'voices-version.txt') $Src -Force
    Write-Host "$got downloaded, $kept there already; every file matches the list."
    Write-Host "Now install them from an administrator PowerShell, with WoW closed:  & `"$PSCommandPath`" -LocalCert"
    return
}

if ($Test -and -not $Child) {
    # Run the test in a child process: SAPI keeps the engine DLL loaded in whatever process speaks, which would block
    # the next install from this window.
    powershell -NoProfile -ExecutionPolicy Bypass -File $PSCommandPath -Test -Child
    return
}
if ($Test) {
    # Times StyleTTS2 voices against the Spoken Players (sherpa-onnx Piper) human female voice on the same lines.
    # The first line includes loading the model; the next two are warm. In-game timings: %LOCALAPPDATA%\StyleTTS2 Voices\st2sapi.log.
    Add-Type -AssemblyName System.Speech
    $lines = @('{sp:0}Take the road east through the forest until you reach the bridge.',
               '{sp:0}Have you spoken to the captain yet? He has been waiting for you since dawn.',
               '{sp:0}Be careful out there, friend.')
    $voices = (New-Object System.Speech.Synthesis.SpeechSynthesizer).GetInstalledVoices() | Where-Object {
        $_.VoiceInfo.Name -like 'StyleTTS2 *' -or $_.VoiceInfo.Id -eq 'QuestToSpeech_human_female' }
    foreach ($v in $voices) {
        $s = New-Object System.Speech.Synthesis.SpeechSynthesizer   # fresh synthesizer per voice
        $s.SetOutputToNull()                                        # time synthesis only, not playback
        Write-Host "$($v.VoiceInfo.Name)  [$($v.VoiceInfo.Id)]"
        $s.SelectVoice($v.VoiceInfo.Name)
        $i = 0
        foreach ($l in $lines) {
            $t = [Diagnostics.Stopwatch]::StartNew(); $s.Speak($l)
            Write-Host ("  {0}: {1:N2} s" -f $(if ($i++ -eq 0) { 'first line (with load)' } else { 'warm line' }), $t.Elapsed.TotalSeconds)
        }
        $s.Dispose()
    }
    return
}

$admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) { throw 'Run this from an administrator PowerShell.' }
if (Get-Process Wow -ErrorAction SilentlyContinue) { throw 'Close WoW first (it keeps the engine DLL loaded).' }

Get-ChildItem $Tokens | Where-Object { $_.PSChildName -like 'QuestToSpeech_st2_*' } | ForEach-Object { Remove-Item $_.PSPath -Recurse -Force }
if (Test-Path $ClsKey) { Remove-Item $ClsKey -Recurse -Force }
$CertSubject = 'CN=StyleTTS2 Voices test engine (local, this PC only)'
function Remove-OurCertificates {
    foreach ($store in 'Cert:\LocalMachine\Root', 'Cert:\LocalMachine\TrustedPublisher', 'Cert:\CurrentUser\My') {
        # Windows stores the subject quoted (it has a comma): CN="StyleTTS2 ...", so -eq never matched and each dev install
        # left its certificate behind. Match the name inside it instead.
        Get-ChildItem $store | Where-Object { $_.Subject -like "*$($CertSubject.Substring(3))*" } | ForEach-Object {
            Remove-Item $_.PSPath -DeleteKey -ErrorAction SilentlyContinue
            if (Test-Path $_.PSPath) { Remove-Item $_.PSPath }
        }
    }
}
# A release is signed with the project's Certum certificate, which Windows trusts: there is nothing to add to the
# certificate stores. A test build (and every release up to v1.3.1) is signed with a certificate made for that build
# only, its private key deleted in the build (tools/Sign-Release.ps1). Its public part ships beside it as engine.cer:
# the install trusts that one instead of making its own.
function Remove-ReleaseCertificate {
    $cer = Join-Path $App 'engine.cer'
    if (-not (Test-Path $cer)) { return }
    $t = (New-Object Security.Cryptography.X509Certificates.X509Certificate2 $cer).Thumbprint
    foreach ($store in 'Cert:\LocalMachine\Root', 'Cert:\LocalMachine\TrustedPublisher') {
        if (Test-Path "$store\$t") { Remove-Item "$store\$t" }
    }
}
if ($Remove -or $Unregister) {
    Remove-OurCertificates
    Remove-ReleaseCertificate
    if ($Remove -and (Test-Path $App)) { Remove-Item $App -Recurse -Force }
    Write-Host $(if ($Remove) { 'StyleTTS2 voices removed.' } else { 'StyleTTS2 voices unregistered (files kept).' })
    if ($LogFile) { Stop-Transcript | Out-Null }
    return
}

if (-not (Test-Path (Join-Path $Src 'st2sapi.dll'))) { throw "no build at $Src" }
$releaseCer = Join-Path $Src 'engine.cer'
# Signed by a public authority, as a release is (not merely by a certificate this PC was made to trust: a dev build's
# is its own issuer).
function Test-PublicSignatures([string]$dir) {
    foreach ($f in Get-ChildItem $dir -Filter *.dll) {
        $sig = Get-AuthenticodeSignature $f.FullName
        if ($sig.Status -ne 'Valid' -or $sig.SignerCertificate.Issuer -eq $sig.SignerCertificate.Subject) { return $false }
    }
    return $true
}
# -LocalCert: the release's signatures are not used, nor its engine.cer; the DLLs are signed here as a dev build's are.
$useRelease = (Test-Path $releaseCer) -and -not $LocalCert
$usePublic = -not $useRelease -and -not $LocalCert -and (Test-PublicSignatures $Src)
if ($Register) {
    # The setup has put the files in place: a setup only ever installs a signed engine.
    if (-not $useRelease -and -not $usePublic) { throw "the engine in $App is not signed, and has no engine.cer: -Register is for a release (signed) install" }
} else {
    New-Item -ItemType Directory -Force $App | Out-Null
    Remove-ReleaseCertificate  # the previous install's, if any (a dev build replacing a release, or a new certificate)
    Copy-Item (Join-Path $Src '*') $App -Recurse -Force -Exclude '*.obj', '*.exp', '*.lib', '*.wav', 'voices-list'
    # Copy-Item keeps the read-only attribute (files from a read-only place): the setup would then ask about each one.
    Get-ChildItem $App -Recurse -File | Where-Object { $_.IsReadOnly } | ForEach-Object { $_.IsReadOnly = $false }
    if (-not $useRelease) { Remove-Item (Join-Path $App 'engine.cer') -ErrorAction SilentlyContinue }
    # No version beside these voices: none from an earlier install either (it would be another set's).
    if (-not (Test-Path (Join-Path $Src 'voices-version.txt'))) { Remove-Item (Join-Path $App 'voices-version.txt') -ErrorAction SilentlyContinue }
}

# WoW only loads signed voice engines (and signed DLLs they load: libespeak-ng.dll; onnxruntime is Microsoft's).
# A release's signatures are left as they are. Otherwise, as Spoken Players' Sign-Engine.ps1: a fresh self-signed code-signing certificate, trusted on this PC (Trusted Root
# and Trusted Publishers), signs every DLL here that has no valid signature; then its private key is deleted, so it
# can sign nothing else, ever. -Remove takes the certificates out again.
Remove-OurCertificates
if ($usePublic) {
    foreach ($f in Get-ChildItem $App -Filter *.dll) {
        $sig = Get-AuthenticodeSignature $f.FullName
        if ($sig.Status -ne 'Valid') { throw "$($f.Name) is not validly signed ($($sig.Status)): a damaged or changed release?" }
        Write-Host "$($f.Name): signed by $($sig.SignerCertificate.Subject)"
    }
} elseif ($useRelease) {
    $release = New-Object Security.Cryptography.X509Certificates.X509Certificate2 $releaseCer
    foreach ($store in 'Cert:\LocalMachine\Root', 'Cert:\LocalMachine\TrustedPublisher') { Import-Certificate -FilePath $releaseCer -CertStoreLocation $store | Out-Null }
    Write-Host "trusted the release certificate $($release.Thumbprint) ($($release.Subject))"
    foreach ($f in Get-ChildItem $App -Filter *.dll) {
        $sig = Get-AuthenticodeSignature $f.FullName
        if ($sig.Status -ne 'Valid') { throw "$($f.Name) is not validly signed ($($sig.Status)): a damaged or changed release?" }
        Write-Host "$($f.Name): signed by $($sig.SignerCertificate.Subject)"
    }
} else {
$cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $CertSubject -CertStoreLocation 'Cert:\CurrentUser\My' `
    -KeyExportPolicy NonExportable -KeyAlgorithm RSA -KeyLength 3072 -HashAlgorithm SHA256 -NotAfter (Get-Date).AddYears(10) `
    -TextExtension @('2.5.29.19={critical}{text}CA=false')
$cer = Join-Path $env:TEMP 'st2_engine.cer'
Export-Certificate -Cert $cert -FilePath $cer | Out-Null
foreach ($store in 'Cert:\LocalMachine\Root', 'Cert:\LocalMachine\TrustedPublisher') { Import-Certificate -FilePath $cer -CertStoreLocation $store | Out-Null }
foreach ($f in Get-ChildItem $App -Filter *.dll) {
    $sig = Get-AuthenticodeSignature $f.FullName
    # -LocalCert re-signs the release's DLLs too (their certificate is not trusted here), all but Microsoft's onnxruntime.
    $microsoft = $sig.Status -eq 'Valid' -and $sig.SignerCertificate.Subject -like '*O=Microsoft Corporation*'
    if ($sig.Status -ne 'Valid' -or ($LocalCert -and -not $microsoft)) {
        $sig = Set-AuthenticodeSignature -FilePath $f.FullName -Certificate $cert -HashAlgorithm SHA256
        if ($sig.Status -ne 'Valid') { throw "signing $($f.Name) failed: $($sig.Status) $($sig.StatusMessage)" }
        Write-Host "signed $($f.Name): $($sig.Status)"
    } else { Write-Host "$($f.Name): already signed by $($sig.SignerCertificate.Subject)" }
}
Remove-Item "Cert:\CurrentUser\My\$($cert.Thumbprint)" -DeleteKey
Remove-Item $cer
Write-Host "signed with a certificate made on this PC; its private key is deleted, so it can sign nothing else"
}

$dll = Join-Path $App 'st2sapi.dll'
# 2026-12-13 (engine 1.4.0): each model also as models\<model>.ort, made by the engine just copied (as the setup's
# PrepareOrtModels does): it loads with no per-user cache and no slow first load. Made anew on every copy (an .ort only
# fits the onnxruntime that wrote it). Once made and checked, the installed .onnx goes: one copy of each model is enough
# (the one beside this script stays). A conversion that fails is tried 3 times, then this stops. Then this user's old engine
# caches (%LOCALAPPDATA%\StyleTTS2 Voices\<model>.onnx.<key>.ort) go: nothing uses them now.
if (-not $Register) {
    $models = Join-Path $App 'models'
    Get-ChildItem $models -File -Filter '*.ort.tmp' -ErrorAction SilentlyContinue | Remove-Item -Force
    foreach ($m in Get-ChildItem $models -File -Filter '*.onnx' -ErrorAction SilentlyContinue) {
        for ($try = 1; ; $try++) {
            $p = Start-Process -FilePath "$env:WINDIR\System32\rundll32.exe" -ArgumentList "`"$dll`",ConvertModel `"$($m.FullName)`"" -Wait -PassThru -WindowStyle Hidden
            if ($p.ExitCode -eq 0) { break }
            if ($try -ge 3) { throw "could not make models\$($m.BaseName).ort, 3 times (the engine log says why: %LOCALAPPDATA%\StyleTTS2 Voices\st2sapi.log). Check the disk's free space and your antivirus, then run this again" }
            Start-Sleep -Seconds (2 * $try)
        }
        Remove-Item -LiteralPath $m.FullName -Force
        Write-Host "made models\$($m.BaseName).ort"
    }
    # The setup's list of the .ort files it made: these may be other models, so it is to download its own again.
    Remove-Item (Join-Path $models 'ort-files.txt') -Force -ErrorAction SilentlyContinue
    Get-ChildItem (Join-Path $env:LOCALAPPDATA 'StyleTTS2 Voices') -File -Filter '*.onnx.*.ort' -ErrorAction SilentlyContinue | Remove-Item -Force -ErrorAction SilentlyContinue
}

New-Item -Path "$ClsKey\InprocServer32" -Force | Out-Null
Set-ItemProperty $ClsKey '(default)' 'StyleTTS2 SAPI engine'
Set-ItemProperty "$ClsKey\InprocServer32" '(default)' $dll
Set-ItemProperty "$ClsKey\InprocServer32" 'ThreadingModel' 'Both'

# One SAPI voice, the token QuestToSpeech_st2_<Token> named Name, speaking with the styles\<model> folder $d.
function Register-Voice([string]$Token, [string]$name, $d) {
    $m = $d.Name; $key = "$Tokens\QuestToSpeech_st2_$Token"
    $gender = if ($m -like '*_female') { 'Female' } else { 'Male' }
    New-Item -Path "$key\Attributes" -Force | Out-Null
    Set-ItemProperty $key '(default)' $name
    Set-ItemProperty $key '409' $name
    Set-ItemProperty $key 'CLSID' $Clsid
    # A voice's own model (models\<model>.onnx, e.g. a fine-tune) wins over the shared model.onnx;
    # styles\<model>\espeak.txt names its espeak accent (en-029 for trolls), default en-us.
    # (models\<model>.front.onnx + .gen.onnx alone = a streaming-only model: the engine looks for them beside ModelPath)
    # styles\<model>\model.txt (2026-11-28): the name of a shared accent-group model in models\ (e.g. draenei_shared), so
    # several packs' voices use ONE model file, which the engine loads once (GetSharedEngine keys on the path).
    $mt = Join-Path $d.FullName 'model.txt'
    $mname = if (Test-Path $mt) { (Get-Content $mt -First 1).Trim() } else { $m }
    $own = Join-Path $App "models\$mname.onnx"
    $ownStream = Join-Path $App "models\$mname.front.onnx"
    $ownOrt = Join-Path $App "models\$mname.front.ort"  # its .onnx is deleted once this is made (above)
    Set-ItemProperty $key 'ModelPath' $(if ((Test-Path $own) -or (Test-Path $ownStream) -or (Test-Path $ownOrt) -or (Test-Path (Join-Path $App "models\$mname.ort"))) { $own } else { Join-Path $App 'model.onnx' })
    $esp = Join-Path $d.FullName 'espeak.txt'
    Set-ItemProperty $key 'EspeakVoice' $(if (Test-Path $esp) { (Get-Content $esp -First 1).Trim() } else { 'en-us' })
    Set-ItemProperty $key 'StyleDir' $d.FullName
    Set-ItemProperty $key 'DataDir' $App
    New-ItemProperty $key 'Threads' -Value $Threads -PropertyType DWord -Force | Out-Null
    New-ItemProperty $key 'ShoutBlend' -Value $ShoutBlend -PropertyType DWord -Force | Out-Null
    New-ItemProperty $key 'ShoutStrong' -Value $ShoutStrong -PropertyType DWord -Force | Out-Null  # 2026-12-05: clear shouts (graded)
    New-ItemProperty $key 'LivelyBlend' -Value $LivelyBlend -PropertyType DWord -Force | Out-Null  # 2026-12-05: lively style in the calm one
    if ($MaxModels -ge 0) { New-ItemProperty $key 'MaxModels' -Value $MaxModels -PropertyType DWord -Force | Out-Null }
    New-ItemProperty $key 'IdleMinutes' -Value $IdleMinutes -PropertyType DWord -Force | Out-Null
    New-ItemProperty $key 'DirectPlayback' -Value $DirectPlayback -PropertyType DWord -Force | Out-Null
    Set-ItemProperty "$key\Attributes" 'Name' $name
    Set-ItemProperty "$key\Attributes" 'Gender' $gender
    Set-ItemProperty "$key\Attributes" 'Age' 'Adult'
    Set-ItemProperty "$key\Attributes" 'Language' '409'
    Set-ItemProperty "$key\Attributes" 'Vendor' 'StyleTTS2 test'
    Write-Host "registered $name"
}
$voiceDirs = @(Get-ChildItem (Join-Path $App 'styles') -Directory -ErrorAction SilentlyContinue)
foreach ($d in $voiceDirs) { Register-Voice $d.Name "StyleTTS2 $(Pretty $d.Name)" $d }
# The voices' version as one more voice, as the setup registers it: WoW tells addons only the voices' names, and the addon
# tells older voices by it. It speaks as the first voice, should anyone pick it.
$versionFile = Join-Path $App 'voices-version.txt'
if ($voiceDirs -and (Test-Path $versionFile)) {
    $version = (Get-Content $versionFile -First 1).Trim()
    if ($version -notmatch '^\d+(\.\d+)*$') { throw "$versionFile is not a version: '$version'" }
    # The engine's version too, when a release's VERSION file ("2.0.0 (abc1234)") is beside the engine or this script:
    # the addon tells an older engine by it. A dev build has none: the addon takes that for older once it asks for a
    # minimum engine version.
    $engineVersion = ''
    foreach ($f in @((Join-Path $App 'VERSION'), (Join-Path $PSScriptRoot 'VERSION'))) {
        if (-not $engineVersion -and (Test-Path $f) -and ((Get-Content $f -First 1) -match '^(\d+(\.\d+)*)')) { $engineVersion = " Engine $($Matches[1])" }
    }
    Register-Voice 'version' "Quest To Speech StyleTTS2 Voices $version$engineVersion" $voiceDirs[0]
} elseif ($voiceDirs) {
    Write-Warning "no voices-version.txt in ${App}: the addon will report these voices as older (copy installer\voices-version.txt beside them)"
}
if (-not (Get-ChildItem (Join-Path $App 'styles') -Directory -ErrorAction SilentlyContinue)) {
    Write-Warning "no voices in $App\styles: the engine is installed, but there is nothing to speak with yet"
}
Write-Host "Installed to $App. Test outside WoW:  & `"$PSCommandPath`" -Test"
if ($LogFile) { Stop-Transcript | Out-Null }
