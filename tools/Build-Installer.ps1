<#
.SYNOPSIS
    Builds the voices' setup, QuestToSpeechVoices-Setup.exe (installer\QuestToSpeechVoices.iss), into out-setup\.

.DESCRIPTION
    Needs Inno Setup 6 (ISCC.exe) and the signed release package (-Engine: pkg\QuestToSpeechEngine as the release
    workflow packages it, or an unzipped QuestToSpeechEngine.zip). Reads installer\voices-info.txt (every voice file,
    its SHA-256 and size; tools/voices-info.py writes it), installer\voices-version.txt (the voices' version, which
    tools/voices-info.py writes too: the setup registers it, with its own -Version as the engine's, as the voice
    "Quest To Speech StyleTTS2 Voices <version> Engine <setup version>", by which the addon tells older voices and an
    older engine) and installer\voices-source.json (the Hugging Face repository), and:
      - checks that Hugging Face has each model as listed (by SHA-256), at the repository's commit now (or the one
        voices-source.json pins): the setup downloads from that commit, so a model changed on Hugging Face later never
        reaches a setup built before (it would fail its hash check)
      - puts the voices' small files (style files, model.txt, espeak.txt) in the setup, from -Local when they are
        there as listed, else downloaded from that commit and checked
      - writes installer\build\voices.iss and voices-code.iss (what the setup installs), compiles the setup

    voices-source.json "placeholder": true (its repository is the old Spoken Players one, which has none of these
    files): Hugging Face lacking them is only a warning, and groups whose small files are nowhere are left out, so the
    setup still compiles (with no voices: the engine only). Such a setup installs models only from a voices folder
    beside it: build it with -Local.

    -Local <voices folder> (install.ps1's layout, models\ + styles\ as st2sapi_build\out, or the Hugging Face layout):
    the models Hugging Face does not have as listed are copied into <Out>\voices\, where the setup takes them from (it
    looks there for any model it needs); keep that folder beside the setup.

    -Certum: signs the setup and its uninstaller with the project's Certum certificate (tools\Sign-Certum.ps1, which
    says what it needs). The engine must be signed with it too (tools\Sign-Release.ps1 -Certum).

    -Unsigned: an engine without signatures (a dev build), to test the build only: the setup refuses such an install. -NoCompile: everything but ISCC (writes installer\build\).

.EXAMPLE
    .\tools\Build-Installer.ps1 -Engine C:\temp\QuestToSpeechEngine
    .\tools\Build-Installer.ps1 -Engine C:\temp\QuestToSpeechEngine -Local C:\Users\you\st2sapi_build\out
#>
param(
    [string]$Engine,
    [string]$Local,
    [string]$Out,
    [string]$Version = "$(Get-Date -Format 'yyyy.M.d').$([int](Get-Date -Format 'HHmm'))",
    [switch]$Unsigned,
    [switch]$Certum,
    [switch]$NoCompile
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'  # Windows PowerShell's download progress bar slows downloads to a crawl
$Root = Split-Path $PSScriptRoot -Parent
$Installer = Join-Path $Root 'installer'
$Build = Join-Path $Installer 'build'
if (-not $Engine) { $Engine = Join-Path $Root 'pkg\QuestToSpeechEngine' }
$Engine = (Resolve-Path $Engine).Path
if ($Local) { $Local = (Resolve-Path $Local).Path }
if (-not $Out) { $Out = Join-Path $Root $(if ($Local) { 'out-setup\local' } else { 'out-setup' }) }
$Out = [IO.Path]::GetFullPath([IO.Path]::Combine((Get-Location).Path, $Out))  # Inno Setup's /O as well

function Find-Iscc {
    foreach ($dir in "$env:LOCALAPPDATA\Programs\Inno Setup 6", "${env:ProgramFiles(x86)}\Inno Setup 6", "$env:ProgramFiles\Inno Setup 6") {
        if (Test-Path "$dir\ISCC.exe") { return "$dir\ISCC.exe" }
    }
    throw 'Inno Setup 6 is not installed (https://jrsoftware.org/isdl.php, or: winget install JRSoftware.InnoSetup)'
}
function Get-Sha256([string]$path) { (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLower() }
# A value as an Inno Setup script takes it in quotes: constants' braces doubled, quotes doubled.
function Quote([string]$text) { '"' + $text.Replace('{', '{{').Replace('"', '""') + '"' }
# A model's name from its file: 'tauren_shared.front.onnx' -> 'tauren_shared'.
function Get-ModelName([string]$file) { $file -replace '(\.front|\.gen)?\.onnx$', '' }

# 1. The engine: the release package, signed with the project's Certum certificate, or (a test build) with its build's
#    certificate, whose public part, engine.cer, is in it.
if ($Unsigned -and $Certum) { throw '-Unsigned and -Certum exclude each other' }
$iscc = if ($NoCompile) { $null } else { Find-Iscc }
foreach ($f in 'st2sapi.dll', 'libespeak-ng.dll', 'st2_onnxruntime.dll', 'espeak-ng-data') {
    if (-not (Test-Path (Join-Path $Engine $f))) {
        throw "no $f in $Engine (the release package: pkg\QuestToSpeechEngine, or an unzipped QuestToSpeechEngine.zip)"
    }
}
if ($Unsigned) {
    Write-Warning 'unsigned (-Unsigned): a setup to test the build only; it refuses to register its install'
} else {
    $cer = Join-Path $Engine 'engine.cer'
    if ($Certum -and (Test-Path $cer)) { throw "engine.cer in ${Engine}: signed for a test build, not with -Certum" }
}
if (-not $Unsigned -and -not (Test-Path $cer)) {
    foreach ($dll in 'st2sapi.dll', 'libespeak-ng.dll', 'st2_onnxruntime.dll') {
        $sig = Get-AuthenticodeSignature (Join-Path $Engine $dll)
        # Valid on this PC is not enough: a dev build's own certificate, trusted here only, is that too.
        if ($sig.Status -ne 'Valid' -or ($dll -ne 'st2_onnxruntime.dll' -and $sig.SignerCertificate.Issuer -notlike '*Certum*')) {
            throw "$dll is not signed with the Certum certificate ($($sig.Status)), and there is no engine.cer in $Engine (tools\Sign-Release.ps1)"
        }
        Write-Host "${dll}: signed by $($sig.SignerCertificate.Thumbprint)"
    }
} elseif (-not $Unsigned) {
    $cert = New-Object Security.Cryptography.X509Certificates.X509Certificate2 $cer
    # This PC need not trust the certificate (UnknownError: its root is not trusted here); the setup has the PCs it
    # installs on trust it (the setup, as install.ps1 -Register).
    foreach ($dll in 'st2sapi.dll', 'libespeak-ng.dll') {
        $sig = Get-AuthenticodeSignature (Join-Path $Engine $dll)
        if ($sig.Status -notin 'Valid', 'UnknownError' -or $sig.SignerCertificate.Thumbprint -ne $cert.Thumbprint) {
            throw "$dll is not signed by engine.cer's certificate ($($sig.Status))"
        }
    }
    Write-Host "engine: $Engine, signed by $($cert.Subject) ($($cert.Thumbprint))"
}
if (-not (Test-Path (Join-Path $Engine 'licenses'))) { Write-Warning "no licenses\ in $Engine (a release package has them: LICENSING.md)" }

# 2. The voices, as published: installer\voices-info.txt.
$files = foreach ($line in Get-Content (Join-Path $Installer 'voices-info.txt')) {
    if ($line -match '^\s*(#|$)') { continue }
    if ($line -notmatch '^([0-9a-f]{64}) (\d+) (\S+)$') { throw "voices-info.txt: not '<sha256> <size> <path>': $line" }
    $hash, $size, $path = $Matches[1], [long]$Matches[2], $Matches[3]
    $p = $path.Split('/')
    # Plain names only: a '..' or a drive letter here would make the setup write outside its folder.
    if ($p | Where-Object { $_ -notmatch '^[A-Za-z0-9_][A-Za-z0-9_.-]*$' }) { throw "voices-info.txt: not a plain path: $path" }
    if ($p.Count -eq 2 -and $p[1] -like '*.onnx') { $dest = "models\$($p[1])"; $model = $true }
    elseif ($p.Count -eq 2 -and $p[1] -like '*.interj') { $dest = "models\$($p[1])"; $model = $false }  # small: the model's marker
    elseif ($p.Count -eq 4 -and $p[1] -eq 'styles') { $dest = "styles\$($p[2])\$($p[3])"; $model = $false }
    else { throw "voices-info.txt: not <group>/<model>.onnx, <group>/<model>.interj or <group>/styles/<voice>/<file>: $path" }
    [pscustomobject]@{ Hash = $hash; Size = $size; Path = $path; Group = $p[0]; Dest = $dest; Model = $model }
}
$groups = @($files | ForEach-Object Group | Select-Object -Unique)
if (-not $groups) { throw 'voices-info.txt lists no files' }
# The voices' version (yyyy.MM.dd.HHmm), for the addon: the setup registers it as one more voice.
$versionFile = Join-Path $Installer 'voices-version.txt'
if (-not (Test-Path $versionFile)) { throw "no $versionFile (tools/voices-info.py writes it with voices-info.txt)" }
$VoicesVersion = (Get-Content $versionFile -TotalCount 1).Trim()
if ($VoicesVersion -notmatch '^\d+(\.\d+)*$') { throw "$versionFile is not a version: '$VoicesVersion'" }

# Where a file is in -Local: the Hugging Face layout, else install.ps1's.
function Find-Local($file) {
    if (-not $Local) { return $null }
    foreach ($c in (Join-Path $Local ($file.Path -replace '/', '\')), (Join-Path $Local $file.Dest)) {
        if (Test-Path -LiteralPath $c) { return $c }
    }
    return $null
}

# 3. Hugging Face: the commit, and which models it has as listed.
$source = Get-Content (Join-Path $Installer 'voices-source.json') -Raw | ConvertFrom-Json
$Repo, $Revision, $Placeholder = $source.repo, $source.revision, [bool]$source.placeholder
if ($Placeholder) {
    Write-Warning "installer\voices-source.json is a PLACEHOLDER ($Repo): Hugging Face lacking the files is only a warning"
}
$Source = "https://huggingface.co/$Repo"
$api = "https://huggingface.co/api/models/$Repo"
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
try {
    if (-not $Revision) { $Revision = (Invoke-RestMethod $api).sha }
} catch {
    if (-not $Placeholder) { throw "cannot read $api ($($_.Exception.Message))" }
    Write-Warning "cannot read $api ($($_.Exception.Message)): revision 'main'"
    $Revision = 'main'
}
$published = @{}  # path -> SHA-256 of the LFS files there
$onHub = @{}      # group -> whether Hugging Face has its folder
foreach ($g in $groups) {
    try {
        $tree = Invoke-RestMethod "$api/tree/$Revision/$g"
        foreach ($e in $tree) { if ($e.lfs) { $published[$e.path] = $e.lfs.oid } }
        $onHub[$g] = $true
    } catch {
        $onHub[$g] = $false
        Write-Host "  ${g}: not on Hugging Face at $($Revision.Substring(0, [Math]::Min(7, $Revision.Length)))"
    }
}

# 4. The small files, into installer\build\voices\<group>\styles\<voice>\: from -Local when they are there as listed,
#    else from Hugging Face (its folder, when it has one), each checked. A group missing any is left out (placeholder)
#    or stops the build.
if (Test-Path $Build) { Remove-Item $Build -Recurse -Force }
New-Item $Build -ItemType Directory | Out-Null
$included = [Collections.Generic.List[string]]::new()
foreach ($g in $groups) {
    $missing = @()
    foreach ($f in $files | Where-Object { $_.Group -eq $g -and -not $_.Model }) {
        $to = Join-Path $Build "voices\$($f.Path -replace '/', '\')"
        New-Item (Split-Path $to) -ItemType Directory -Force | Out-Null
        $from = Find-Local $f
        if ($from -and (Get-Sha256 $from) -eq $f.Hash) { Copy-Item -LiteralPath $from $to; continue }
        if ($onHub[$g]) {
            try {
                Invoke-WebRequest "$Source/resolve/$Revision/$($f.Path)" -OutFile $to -UseBasicParsing
                if ((Get-Sha256 $to) -eq $f.Hash) { continue }
            } catch { }
            Remove-Item -LiteralPath $to -ErrorAction SilentlyContinue
        }
        $missing += $f.Path
    }
    if ($missing) {
        $what = "${g}: $($missing.Count) voice files neither in -Local nor on Hugging Face as listed (e.g. $($missing[0]))"
        if (-not $Placeholder) { throw $what }
        Write-Warning "leaving out $what"
        Remove-Item (Join-Path $Build "voices\$g") -Recurse -Force -ErrorAction SilentlyContinue
        continue
    }
    $included.Add($g)
}
$files = @($files | Where-Object { $_.Group -in $included })
$models = @($files | Where-Object Model)
# Each voice's model.txt names one of the models.
$modelNames = @($models | ForEach-Object { Get-ModelName ($_.Path.Split('/')[1]) })
foreach ($mt in $files | Where-Object { $_.Path -like '*/model.txt' }) {
    $name = (Get-Content -LiteralPath (Join-Path $Build "voices\$($mt.Path -replace '/', '\')") -TotalCount 1).Trim()
    if ($name -notin $modelNames) { throw "$($mt.Path) names '$name', which is not among the models ($($modelNames -join ', '))" }
}

# 5. The models: downloaded by the setup from Hugging Face where it has them as listed; -Local: the others copied into
#    <Out>\voices\ for the setup to take from beside it.
$unpublished = @($models | Where-Object { $published[$_.Path] -ne $_.Hash })
$beside = @()
if ($Local) {
    $voicesOut = Join-Path $Out 'voices'
    foreach ($m in $unpublished) {
        $from = Find-Local $m
        if (-not $from) { continue }
        $to = Join-Path $voicesOut ($m.Path -replace '/', '\')
        if (-not ((Test-Path -LiteralPath $to) -and (Get-Item -LiteralPath $to).Length -eq $m.Size -and (Get-Sha256 $to) -eq $m.Hash)) {
            if ((Get-Sha256 $from) -ne $m.Hash) { Write-Warning "$from is not the listed $($m.Path) (voices-info.txt is older or newer)"; continue }
            New-Item (Split-Path $to) -ItemType Directory -Force | Out-Null
            Copy-Item -LiteralPath $from $to -Force
        }
        $beside += $m
    }
    # Nothing else in <Out>\voices: a model left there from before would only be copied and found not to match.
    if (Test-Path $voicesOut) {
        $keep = @($beside | ForEach-Object { Join-Path $voicesOut ($_.Path -replace '/', '\') })
        Get-ChildItem $voicesOut -File -Recurse | Where-Object { $_.FullName -notin $keep } | Remove-Item
    }
}
$nowhere = @($unpublished | Where-Object { $_ -notin $beside })
if ($nowhere) {
    $what = "not on Hugging Face ($Source at $Revision) as listed: $($nowhere.Path -join ', ')"
    if (-not $Placeholder) { throw "$what. Build with -Local <voices folder> for the setup to install them from a voices folder beside it" }
    Write-Warning "$what (placeholder): the setup cannot install them unless they are in a voices folder beside it"
}

# 6. What the setup installs: voices.iss (numbers for its pages, and the small files) and voices-code.iss (every file,
#    for its [Code]).
$bytes = [long]($models | Measure-Object Size -Sum).Sum
$voiceCount = @($files | Where-Object { $_.Dest -like 'styles\*' } | ForEach-Object { $_.Dest.Split('\')[1] } | Select-Object -Unique).Count
$iss = [Collections.Generic.List[string]]::new()
$iss.Add('; Written by tools\Build-Installer.ps1 for this build: do not edit.')
$iss.Add("#define Source `"$Source`"")
$iss.Add("#define Revision `"$Revision`"")
$iss.Add("#define Placeholder $(if ($Placeholder) { 1 } else { 0 })")
$iss.Add("#define GroupCount `"$($included.Count)`"")
$iss.Add("#define VoiceCount `"$voiceCount`"")
$iss.Add("#define ModelCount `"$($models.Count)`"")
$iss.Add("#define DownloadSize `"$('{0:0.00}' -f ($bytes / 1GB)) GB`"")
$iss.Add("#define DownloadBytes `"$bytes`"")
$iss.Add("#define VoicesVersion `"$VoicesVersion`"")
$iss.Add('')
$iss.Add('[Files]')
# voices-version.txt in the install folder too: install.ps1 -Register registers the version voice from it.
[IO.File]::WriteAllText((Join-Path $Build 'voices-version.txt'), "$VoicesVersion`r`n")
$iss.Add("Source: $(Quote (Join-Path $Build 'voices-version.txt')); DestDir: `"{app}`"; Flags: ignoreversion")
foreach ($g in $included) {
    $iss.Add("Source: $(Quote (Join-Path $Build "voices\$g\styles\*")); DestDir: `"{app}\styles`"; Flags: ignoreversion recursesubdirs createallsubdirs")
    if ($files | Where-Object { $_.Group -eq $g -and $_.Dest -like 'models\*.interj' }) {
        $iss.Add("Source: $(Quote (Join-Path $Build "voices\$g\*.interj")); DestDir: `"{app}\models`"; Flags: ignoreversion")
    }
}
[IO.File]::WriteAllLines((Join-Path $Build 'voices.iss'), $iss, (New-Object Text.UTF8Encoding $true))
$code = [Collections.Generic.List[string]]::new()
$code.Add('{ Written by tools\Build-Installer.ps1 for this build: do not edit. }')
$code.Add('procedure AddVoiceFiles;')
$code.Add('begin')
foreach ($f in $files) {
    $args4 = @($f.Group, $f.Path, $f.Dest, $f.Hash) | ForEach-Object { "'" + $_.Replace("'", "''") + "'" }
    $code.Add("  AddFile($($args4 -join ', '), $($f.Size), $(if ($f.Model) { 'True' } else { 'False' }));")
}
$code.Add('end;')
[IO.File]::WriteAllLines((Join-Path $Build 'voices-code.iss'), $code, [Text.Encoding]::ASCII)  # included in [Code]: no BOM

# 7. The setup.
Write-Host ''
Write-Host "voices: $($included.Count) of $($groups.Count) groups ($($included -join ', ')), $voiceCount voices, $($models.Count) models, $('{0:0.00}' -f ($bytes / 1GB)) GB"
Write-Host "  from $Source at $Revision$(if ($Placeholder) { ' (PLACEHOLDER)' })"
Write-Host "  version $VoicesVersion (the voice 'Quest To Speech StyleTTS2 Voices $VoicesVersion', for the addon)"
if ($beside) { Write-Host "  from $voicesOut (beside the setup): $($beside.Path -join ', ')" -ForegroundColor Yellow }
if ($NoCompile) { Write-Host "not compiled (-NoCompile): $Build"; return }
$arguments = @('/Q', "/O$Out", "/DVersion=$Version", "/DEngine=$Engine", "/DBuild=$Build", "/DRepoRoot=$Root",
               (Join-Path $Installer 'QuestToSpeechVoices.iss'))
if ($Unsigned) { $arguments = @('/DUnsigned') + $arguments }
if ($Certum) {
    # Inno Setup has the uninstaller, then the setup, signed by this command ($f: the file, $q: a quote).
    $sign = 'powershell.exe -NoProfile -ExecutionPolicy Bypass -File $q' + (Join-Path $PSScriptRoot 'Sign-Certum.ps1') + '$q $f'
    $arguments = @('/DSignCertum', "/Scertum=$sign") + $arguments
}
& $iscc @arguments
if ($LASTEXITCODE -ne 0) { throw "Inno Setup could not compile the setup (exit code $LASTEXITCODE)" }
$setup = Get-Item (Join-Path $Out 'QuestToSpeechVoices-Setup.exe')
if ($Certum) {
    $sig = Get-AuthenticodeSignature $setup.FullName
    if ($sig.Status -ne 'Valid') { throw "the setup is not validly signed ($($sig.Status))" }
}
Write-Host "Built: $($setup.FullName) ($([Math]::Round($setup.Length / 1MB, 1)) MB), version $Version" -ForegroundColor Green
