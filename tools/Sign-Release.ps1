<#
.SYNOPSIS
    Signs a release build with the kept release certificate: every .dll and .exe in -Dir without a valid signature
    (st2sapi.dll, libespeak-ng.dll; onnxruntime is Microsoft's). WoW only loads signed voice engines,
    and signed DLLs they load.

.DESCRIPTION
    -Pfx is the release certificate (the release workflow writes it from the repository's SIGNING_PFX_BASE64 secret;
    tools/new-signing-cert.sh makes it); its password comes from the environment variable SIGNING_PFX_PASSWORD.
    The signatures are timestamped, so they stay valid after the certificate expires. The certificate's public part
    goes beside the files as engine.cer: install.ps1 has the PC trust it (Trusted Root and Trusted Publishers)
    instead of making a throwaway certificate of its own. Nothing is trusted or changed on this PC.

    -Setup: -Dir holds the voices' setup (tools/Build-Installer.ps1), not the engine: its .exe is signed, no engine.cer.

.EXAMPLE
    $env:SIGNING_PFX_PASSWORD = '...'; .\tools\Sign-Release.ps1 -Pfx C:\path\to\signing.pfx -Dir out
#>
param([Parameter(Mandatory)][string]$Pfx, [Parameter(Mandatory)][string]$Dir, [switch]$Setup)

$ErrorActionPreference = 'Stop'
$flags = [Security.Cryptography.X509Certificates.X509KeyStorageFlags]::UserKeySet
$cert = New-Object Security.Cryptography.X509Certificates.X509Certificate2 ((Resolve-Path $Pfx).Path, $env:SIGNING_PFX_PASSWORD, $flags)
if (-not $cert.HasPrivateKey) { throw "$Pfx has no private key" }
Write-Host "certificate $($cert.Thumbprint) ($($cert.Subject)), valid until $($cert.NotAfter.ToString('yyyy-MM-dd'))"
if (-not $Setup) {
    [IO.File]::WriteAllBytes((Join-Path $Dir 'engine.cer'), $cert.Export([Security.Cryptography.X509Certificates.X509ContentType]::Cert))
}

$files = @(Get-ChildItem $Dir -File | Where-Object { $_.Extension -in '.dll', '.exe' })
if ($Setup) { if (-not $files) { throw "nothing to sign in $Dir" } }
elseif (-not ($files | Where-Object Name -eq 'st2sapi.dll')) { throw "no st2sapi.dll in $Dir" }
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
