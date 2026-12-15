<#
.SYNOPSIS
    Builds what WoW players on Linux need: QuestToSpeechVoices-Linux.zip, holding install.sh, sapifix.dll (signed),
    sapifix.cer (not with -Certum) and README.md. By default into out-wine\. Ported from the Spoken Players voicepack's
    wine\Build-Wine.ps1 (GPL-3.0).

.DESCRIPTION
    Needs Visual Studio's C++ build tools (MSVC and the Windows SDK: the "Desktop development with
    C++" workload, which the engine's build needs too); found with vswhere. No administrator.

      1. Compiles sapifix.dll (sapifix.c, sapifix.def) with MSVC, the C runtime linked in (/MT), so it
         needs nothing in a Wine prefix but Wine.
      2. Signs it as install.ps1 signs a dev engine (WoW loads no SAPI DLL whose
         signature it does not trust): a self-signed certificate for code signing only, made for this
         build, its private key deleted straight after. Unlike the engine's, it is never trusted on
         this PC: SapiFix is for Wine prefixes only, where install.sh trusts it. Its public part is
         sapifix.cer. With -Certum (releases): signed with the project's Certum certificate instead
         (tools\Sign-Certum.ps1), whose root Wine takes from Linux's own; there is no sapifix.cer.
      3. Writes the zip's install.sh: the repository's, with the SHA-256 of sapifix.dll and sapifix.cer
         (and with -Setup -Tag, the setup's address and SHA-256) filled in.
      4. Zips install.sh, sapifix.dll, sapifix.cer and README.md into one folder, QuestToSpeechVoices-Linux.
         A zip made on Windows keeps no Unix permissions, so players run it with `bash install.sh`.

    What it builds is GPL-3.0-or-later, as the engine is: hand out its source with it (LICENSE).
    The intermediate files are in out-wine\build\ (not in git).

    -Setup <QuestToSpeechVoices-Setup.exe> -Tag <release tag>: the voices' setup this zip goes with (the release
    workflow passes the one it has just built). install.sh then downloads that release's setup, not the latest, and
    runs it only if its SHA-256 is this file's. Without them (a dev build) it downloads the latest release's, unchecked.

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File wine\Build-Wine.ps1
    powershell -ExecutionPolicy Bypass -File wine\Build-Wine.ps1 -Out C:\temp\try
#>
param([string]$Out, [string]$Setup, [string]$Tag, [switch]$Certum)

$ErrorActionPreference = 'Stop'
$Wine = $PSScriptRoot
$Root = Split-Path $Wine -Parent
$Build = Join-Path $Root 'out-wine\build'
$Obj = Join-Path $Build 'obj'
if (-not $Out) { $Out = Join-Path $Root 'out-wine' }
$Out = [IO.Path]::GetFullPath([IO.Path]::Combine((Get-Location).Path, $Out))
# No comma in it: Windows would store it quoted, and the -eq below would never find a left-over one.
$Subject = 'CN=Quest To Speech SapiFix - this build only'

# ---- MSVC: vcvars64.bat's environment, taken into this session ------------------------------------

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path $vswhere)) { throw 'Visual Studio (or its Build Tools) is not installed: vswhere.exe is missing.' }
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'No Visual Studio with the C++ build tools (MSVC x64): add the "Desktop development with C++" workload.' }
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
# Through a .cmd file of its own: cmd /c "<path with spaces>" && set loses the quotes.
$probe = Join-Path ([IO.Path]::GetTempPath()) "qts-vcvars-$PID.cmd"
Set-Content $probe "@call `"$vcvars`" >nul 2>&1`r`n@set" -Encoding ASCII
try {
    foreach ($line in & cmd.exe /d /c $probe) {
        if ($line -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2]) }
    }
} finally {
    Remove-Item $probe -ErrorAction SilentlyContinue
}
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) { throw "vcvars64.bat gave no cl.exe ($vcvars)" }

function Invoke-Tool([string]$tool, [string[]]$arguments) {
    & $tool @arguments
    if ($LASTEXITCODE) { throw "$tool failed (exit code $LASTEXITCODE)" }
}

New-Item -ItemType Directory -Force $Obj | Out-Null
# Warnings at level 3; a function called without a declaration is an error, never an int-returning
# guess (a pointer cut to 32 bits).
$cflags = @('/nologo', '/O2', '/MT', '/W3', '/we4013', '/std:c11', '/utf-8', '/D_CRT_SECURE_NO_WARNINGS')

# ---- 1. sapifix.dll ------------------------------------------------------------------------------

$dll = Join-Path $Build 'sapifix.dll'
$cer = Join-Path $Build 'sapifix.cer'
Push-Location $Wine
try {
    Invoke-Tool cl.exe ($cflags + @('/LD', 'sapifix.c', "/Fo$(Join-Path $Obj 'sapifix.obj')", "/Fe$dll",
        '/link', '/DEF:sapifix.def', "/IMPLIB:$(Join-Path $Obj 'sapifix.lib')",
        'ole32.lib', 'oleaut32.lib', 'uuid.lib', 'sapi.lib', 'shlwapi.lib', 'user32.lib', 'advapi32.lib'))
} finally {
    Pop-Location
}

# ---- 2. signed, with Certum's certificate or one for this build only -----------------------------

Remove-Item $cer -ErrorAction SilentlyContinue  # an earlier build's
if ($Certum) {
    & (Join-Path $Root 'tools\Sign-Certum.ps1') $dll
} else {
# One left by a build that stopped half way: its key goes too.
Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Subject -eq $Subject } |
    ForEach-Object { Remove-Item $_.PSPath -DeleteKey }
$cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $Subject -CertStoreLocation 'Cert:\CurrentUser\My' `
    -KeyExportPolicy NonExportable -KeyAlgorithm RSA -KeyLength 3072 -HashAlgorithm SHA256 -NotAfter (Get-Date).AddYears(10) `
    -TextExtension @('2.5.29.19={critical}{text}CA=false')
try {
    Export-Certificate -Cert $cert -FilePath $cer | Out-Null
    # Its status says the chain ends in a root this PC does not trust: as meant (step 2 above).
    Set-AuthenticodeSignature -FilePath $dll -Certificate $cert -HashAlgorithm SHA256 | Out-Null
} finally {
    Remove-Item "Cert:\CurrentUser\My\$($cert.Thumbprint)" -DeleteKey
}
$signer = (Get-AuthenticodeSignature -FilePath $dll).SignerCertificate
if (-not $signer -or $signer.Thumbprint -ne $cert.Thumbprint) { throw "sapifix.dll did not get signed" }
Write-Host "sapifix.dll signed: $($cert.Thumbprint) (private key deleted)"
}

# ---- 3. the zip's install.sh: what it installs, pinned by SHA-256 --------------------------------

# install.sh runs in bash: Windows line ends would break it (.gitattributes keeps it LF).
$script = [IO.File]::ReadAllText((Join-Path $Wine 'install.sh'))
if ($script.Contains("`r")) {
    throw 'wine\install.sh has Windows line ends (CRLF): bash would fail on it. Check it out again with LF.'
}
$pins = [ordered]@{
    sapifix_sha256 = (Get-FileHash -LiteralPath $dll -Algorithm SHA256).Hash.ToLower()
}
# Left empty with -Certum: install.sh then expects no sapifix.cer.
if (-not $Certum) { $pins.sapifixcer_sha256 = (Get-FileHash -LiteralPath $cer -Algorithm SHA256).Hash.ToLower() }
# The setup it downloads: that release's file, by its SHA-256.
if ($Setup -or $Tag) {
    if (-not $Setup -or -not $Tag) { throw '-Setup and -Tag go together' }
    if ($Tag -notmatch '^[A-Za-z0-9._-]+$') { throw "not a release tag: $Tag" }
    $pins.setup_url = "https://github.com/androosio/quest-to-speech-engine/releases/download/$Tag/QuestToSpeechVoices-Setup.exe"
    $pins.setup_sha256 = (Get-FileHash -LiteralPath (Resolve-Path $Setup).Path -Algorithm SHA256).Hash.ToLower()
    Write-Host "the setup it downloads: $($pins.setup_url) (SHA-256 $($pins.setup_sha256))"
} else {
    Write-Warning 'no -Setup/-Tag: install.sh downloads the latest release''s setup and does not check it (a dev build)'
}
foreach ($pin in $pins.GetEnumerator()) {
    $line = "(?m)^$($pin.Key)=$"
    if ([regex]::Matches($script, $line).Count -ne 1) { throw "wine\install.sh has no one empty line '$($pin.Key)='" }
    $script = [regex]::Replace($script, $line, "$($pin.Key)=$($pin.Value)")
}
$sh = Join-Path $Build 'install.sh'
[IO.File]::WriteAllText($sh, $script, (New-Object Text.UTF8Encoding $false))

# ---- 4. the zip ----------------------------------------------------------------------------------

New-Item -ItemType Directory -Force $Out | Out-Null
$zip = Join-Path $Out 'QuestToSpeechVoices-Linux.zip'
Remove-Item $zip -ErrorAction SilentlyContinue
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
# Entry by entry, named with '/': PowerShell 5's Compress-Archive writes '\', which unzip on Linux
# takes for part of the file's name.
$archive = [IO.Compression.ZipFile]::Open($zip, [IO.Compression.ZipArchiveMode]::Create)
try {
    $parts = @($sh, $dll, (Join-Path $Wine 'README.md'))
    if (-not $Certum) { $parts += $cer }
    foreach ($file in $parts) {
        $name = 'QuestToSpeechVoices-Linux/' + (Split-Path $file -Leaf)
        [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, $file, $name) | Out-Null
    }
} finally {
    $archive.Dispose()
}
Write-Host "`nBuilt $zip" -ForegroundColor Green
Write-Host 'On Linux: unzip it, then in its folder: bash install.sh' -ForegroundColor Cyan
