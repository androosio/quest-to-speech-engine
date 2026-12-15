<#
.SYNOPSIS
    Signs a build's DLLs (st2sapi.dll, libespeak-ng.dll; onnxruntime is Microsoft's). -Certum: with the project's
    Certum certificate, which Windows trusts (releases). Without it (test builds): with a certificate made for this
    build only, whose private key is deleted before the script ends. Its public part goes beside them as engine.cer.

.DESCRIPTION
    WoW only loads signed voice engines, and signed DLLs they load.

    -Certum (since v1.4.0): tools\Sign-Certum.ps1 signs them; there is no engine.cer, and nothing for a PC to trust.

    Without it: the key is not kept, since one that every install trusted could, if it leaked, sign anything for every
    player's PC. The setup (and install.ps1) has the PC trust engine.cer (Trusted Root and Trusted Publishers), on Windows and
    under Wine alike. Its key no longer exists by then, so nothing else can ever be signed with it; the next release
    has another certificate, and its setup untrusts this one.
    The signatures are timestamped, so they stay valid after the certificate expires. Nothing is trusted on this PC,
    and no administrator is needed (the certificate lives in the current user's store for the length of the run).

.EXAMPLE
    .\tools\Sign-Release.ps1 -Dir out -Version 1.2.3
    .\tools\Sign-Release.ps1 -Dir out -Certum
#>
param([Parameter(Mandatory)][string]$Dir, [string]$Version = 'dev', [switch]$Certum)

$ErrorActionPreference = 'Stop'
$files = @(Get-ChildItem $Dir -File -Filter *.dll)
if (-not ($files | Where-Object Name -eq 'st2sapi.dll')) { throw "no st2sapi.dll in $Dir" }

if ($Certum) {
    $toSign = @()
    foreach ($f in $files) {
        $before = Get-AuthenticodeSignature $f.FullName
        if ($before.Status -eq 'Valid') { Write-Host "$($f.Name): already signed by $($before.SignerCertificate.Subject)" }
        else { $toSign += $f.FullName }
    }
    if ($toSign) { & (Join-Path $PSScriptRoot 'Sign-Certum.ps1') @toSign }
    # The setup trusts an engine.cer when there is one: none may be left from an earlier build.
    Remove-Item (Join-Path $Dir 'engine.cer') -ErrorAction SilentlyContinue
    return
}

$cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject "CN=Quest To Speech StyleTTS2 Engine (build $Version)" `
    -CertStoreLocation 'Cert:\CurrentUser\My' -KeyExportPolicy NonExportable -KeyAlgorithm RSA -KeyLength 3072 `
    -HashAlgorithm SHA256 -NotAfter (Get-Date).AddYears(10) `
    -TextExtension @('2.5.29.19={critical}{text}CA=false')  # an end entity: it can never issue another certificate
try {
    Write-Host "certificate $($cert.Thumbprint) ($($cert.Subject)), made for this build"
    foreach ($f in $files) {
        $before = Get-AuthenticodeSignature $f.FullName
        if ($before.Status -eq 'Valid') { Write-Host "$($f.Name): already signed by $($before.SignerCertificate.Subject)"; continue }
        # The timestamp server fails now and then: up to 4 attempts.
        for ($attempt = 1; ; $attempt++) {
            $sig = Set-AuthenticodeSignature -FilePath $f.FullName -Certificate $cert -HashAlgorithm SHA256 -TimestampServer 'http://timestamp.digicert.com'
            if ($sig.SignerCertificate -and $sig.SignerCertificate.Thumbprint -eq $cert.Thumbprint -and $sig.TimeStamperCertificate) { break }
            if ($attempt -ge 4) { throw "signing $($f.Name) failed: $($sig.Status) $($sig.StatusMessage)" }
            Write-Host "signing $($f.Name) failed ($($sig.Status)), trying again"; Start-Sleep ($attempt * 5)
        }
        Write-Host "signed $($f.Name)"
    }
    [IO.File]::WriteAllBytes((Join-Path (Resolve-Path $Dir).Path 'engine.cer'), $cert.Export([Security.Cryptography.X509Certificates.X509ContentType]::Cert))
} finally {
    # Whatever happened, the private key goes.
    Remove-Item "Cert:\CurrentUser\My\$($cert.Thumbprint)" -DeleteKey
}
if (Test-Path "Cert:\CurrentUser\My\$($cert.Thumbprint)") { throw 'the build certificate is still in the store' }
Write-Host 'private key deleted'
