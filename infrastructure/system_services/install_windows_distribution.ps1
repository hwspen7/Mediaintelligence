[CmdletBinding()]
param(
    [Parameter(Mandatory=$true)][string]$TrustedManifestSha256,
    [Parameter(Mandatory=$true)][string]$TrustedSignerThumbprint,
    [string]$Distribution = $PSScriptRoot,
    [string]$InstallRoot = (Join-Path $env:LOCALAPPDATA "MediaIntelligence\Application"),
    [switch]$NoLaunch
)
$ErrorActionPreference = "Stop"
# This bootstrap runs with Windows PowerShell alone. A release publisher can
# embed the two independently trusted identities in its signed setup wrapper.
# Candidate manifests are deliberately rejected; do not edit them to bypass gates.
if ($TrustedManifestSha256 -notmatch '^[0-9a-fA-F]{64}$' -or
    $TrustedSignerThumbprint -notmatch '^[0-9a-fA-F]{40}$') { throw "Trusted release identities required." }
$Distribution = (Resolve-Path -LiteralPath $Distribution).Path
$Manifest = Join-Path $Distribution "manifest.json"
$Payload = Join-Path $Distribution "payload"
if ((Get-FileHash -LiteralPath $Manifest -Algorithm SHA256).Hash -ne $TrustedManifestSha256) { throw "Manifest identity mismatch." }
$data = Get-Content -LiteralPath $Manifest -Raw | ConvertFrom-Json
if ($data.schema -ne 1 -or $data.profile -ne "standard" -or $data.release_authorized -ne $true -or
    $data.version -notmatch '^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$') { throw "Unauthorized distribution." }
$seen = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::OrdinalIgnoreCase)
$root = (Resolve-Path -LiteralPath $Payload).Path
if ((Get-Item -LiteralPath $root).Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Linked payload." }
foreach ($file in $data.files) {
    $relative = [string]$file.path
    if ($relative -notmatch '^[A-Za-z0-9_. +@,/-]+$' -or $relative.Length -gt 240 -or
        $relative.Split('/') -contains ".." -or $relative.Split('/') -contains "." -or
        $relative.Split('/') -contains "" -or $file.sha256 -notmatch '^[a-fA-F0-9]{64}$' -or
        !$seen.Add($relative)) { throw "Invalid manifest path: $relative" }
    $current = $root
    foreach ($component in $relative.Split('/')) {
        if ($component.EndsWith('.') -or $component.EndsWith(' ') -or
            $component -match '^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(\.|$)') { throw "Invalid package component." }
        $current = Join-Path $current $component
        $entry = Get-Item -LiteralPath $current -Force
        if ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Linked package entry." }
    }
    if ($entry.PSIsContainer -or $entry.Length -ne $file.bytes -or
        (Get-FileHash -LiteralPath $current -Algorithm SHA256).Hash -ne $file.sha256) {
        throw "Package file identity mismatch: $relative"
    }
}
$actual = @(Get-ChildItem -LiteralPath $root -File -Recurse -Force)
if ($actual.Count -ne $seen.Count) { throw "Unexpected package files." }
foreach ($entry in $actual) {
    $relative = $entry.FullName.Substring($root.Length + 1).Replace('\','/')
    if (!$seen.Contains($relative)) { throw "Unexpected package file: $relative" }
}
foreach ($name in @("media_cli.exe","media_bmp_worker.exe","media_video_worker.exe","media_library_review.exe",
                    "media_archive_review.exe","media_desktop.exe","media_quick_scan_worker.exe","media_dashboard_scheduler.exe",
                    "media_onnx_probe.exe")) {
    if (!$seen.Contains($name)) { throw "Required application program missing: $name" }
    $signature = Get-AuthenticodeSignature -LiteralPath (Join-Path $root $name)
    if ($signature.Status -ne "Valid" -or $signature.SignerCertificate.Thumbprint -ne $TrustedSignerThumbprint) {
        throw "Application signature verification failed: $name"
    }
}
foreach ($name in @("runtime/python/python.exe","infrastructure/system_services/release_package.py")) {
    if (!$seen.Contains($name)) { throw "Verified installer runtime missing." }
}
$Python = Join-Path $root "runtime/python/python.exe"
$Installer = Join-Path $root "infrastructure/system_services/release_package.py"
& $Python -I -B $Installer install --root $InstallRoot --source $root --manifest $Manifest --manifest-sha256 $TrustedManifestSha256.ToLowerInvariant()
if ($LASTEXITCODE -ne 0) { throw "Verified installation failed." }
$Installed = Join-Path $InstallRoot ("versions\" + $data.version)
if (!$NoLaunch) { Start-Process -FilePath (Join-Path $Installed "media_desktop.exe") -WorkingDirectory $Installed }
Write-Host "Installation complete: $Installed"
