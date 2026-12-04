# Dot-source it (. tools\Get-Pinned.ps1): a download that must be exactly the file its SHA-256 names, or the build stops.
function Get-Pinned([string]$url, [string]$file, [string]$sha) {
    Invoke-WebRequest $url -OutFile $file -UseBasicParsing
    $got = (Get-FileHash $file -Algorithm SHA256).Hash.ToLower()
    if ($got -ne $sha) { Remove-Item $file; throw "${file}: SHA-256 $got, expected $sha" }
}
