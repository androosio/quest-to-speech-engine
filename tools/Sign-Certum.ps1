<#
.SYNOPSIS
    Signs files (.dll, .exe) with the project's Certum code-signing certificate, in place, and checks the result.

.DESCRIPTION
    The certificate's key never leaves Certum's cloud (SimplySign): ssign (https://github.com/Le-Syl21/ssign, pinned in
    .github/workflows/release.yml) logs in, has Certum sign each file's hash, and adds Certum's intermediate
    certificate and a timestamp, so the signatures stay valid after the certificate expires. Windows trusts the result
    without anything being added to its certificate stores.

    The login is in two environment variables, never on a command line: CERTUM_EMAIL and CERTUM_OTP (the seed of the
    account's one-time codes: whoever has it can sign as the project). In the release workflow they are secrets of
    the protected "signing" environment. ssign keeps its login for 20 minutes in <temp>\ssign: -Forget deletes it.

    Only the one certificate below ($Thumbprint) is accepted: Windows' SmartScreen builds up trust in a certificate, and
    ssign takes the first one in the Certum account, whichever that is. Change it only when the certificate is renewed.

    Run by tools\Sign-Release.ps1 (the engine's DLLs), by Inno Setup (the setup and its uninstaller:
    tools\Build-Installer.ps1 -Certum) and by wine\Build-Wine.ps1 -Certum (sapifix.dll).

.EXAMPLE
    .\tools\Sign-Certum.ps1 out\st2sapi.dll
    .\tools\Sign-Certum.ps1 -Forget
#>
param([Parameter(Position = 0, ValueFromRemainingArguments)][string[]]$Files, [switch]$Forget)

$ErrorActionPreference = 'Stop'
# Valid until 2027-12-16.
$Thumbprint = '12327EA7F69C202D69306866E9353590B61C1846'
if ($Forget) {
    # Where ssign may keep it: XDG_RUNTIME_DIR, else HOME\.cache, else the temp folder.
    $places = @([IO.Path]::GetTempPath())
    if ($env:XDG_RUNTIME_DIR) { $places += $env:XDG_RUNTIME_DIR }
    if ($env:HOME) { $places += Join-Path $env:HOME '.cache' }
    foreach ($p in $places) {
        $session = Join-Path $p 'ssign'
        if (Test-Path $session) { Remove-Item $session -Recurse -Force; Write-Host "deleted the Certum login ($session)" }
    }
    return
}
if (-not $Files) { throw 'no files to sign' }
if (-not $env:CERTUM_EMAIL -or -not $env:CERTUM_OTP) {
    throw 'CERTUM_EMAIL and CERTUM_OTP are not set (the secrets of the "signing" environment)'
}
$ssign = if ($env:SSIGN) { $env:SSIGN } else { 'ssign' }
if (-not (Get-Command $ssign -ErrorAction SilentlyContinue)) { throw "no ssign ($ssign): put it on the PATH, or its path in SSIGN" }

foreach ($f in $Files) {
    $path = (Resolve-Path -LiteralPath $f).Path
    # Certum's cloud or timestamp server may fail now and then: up to 3 attempts. A one-time code works once, so the
    # next attempt waits for the next code (they change every 30 seconds).
    for ($attempt = 1; ; $attempt++) {
        & $ssign -n 'Quest To Speech' -u 'https://www.questtospeech.net' $path
        if ($LASTEXITCODE -eq 0) { break }
        if ($attempt -ge 3) { throw "ssign could not sign $path (exit code $LASTEXITCODE)" }
        Write-Host "signing $path failed, trying again in 35 s"; Start-Sleep 35
    }
    $sig = Get-AuthenticodeSignature -LiteralPath $path
    if ($sig.Status -ne 'Valid') { throw "$path is not validly signed: $($sig.Status) $($sig.StatusMessage)" }
    if ($sig.SignerCertificate.Issuer -notlike '*Certum*') { throw "$path is signed by $($sig.SignerCertificate.Issuer), not Certum" }
    if ($sig.SignerCertificate.Thumbprint -ne $Thumbprint) {
        throw "$path is signed with another Certum certificate, $($sig.SignerCertificate.Thumbprint), not the project's, $Thumbprint"
    }
    if (-not $sig.TimeStamperCertificate) { throw "$path has no timestamp" }
    Write-Host "signed $(Split-Path $path -Leaf): $($sig.SignerCertificate.Thumbprint)"
}
