[CmdletBinding()]
param(
    [string]$Candidate = $PSScriptRoot,
    [Parameter(Mandatory=$true)][string]$Output,
    [switch]$Launch
)
$ErrorActionPreference = "Stop"
$Candidate = (Resolve-Path -LiteralPath $Candidate).Path
if (!(Test-Path -LiteralPath (Join-Path $Candidate "payload\runtime\python\python.exe"))) { throw "Complete distribution candidate required." }
if (Test-Path -LiteralPath $Output) { throw "Choose a new evidence directory." }
New-Item -ItemType Directory -Path $Output | Out-Null
$Output = (Resolve-Path -LiteralPath $Output).Path
$manifestHash = (Get-FileHash -LiteralPath (Join-Path $Candidate "manifest.json") -Algorithm SHA256).Hash.ToLowerInvariant()
$escapedCandidate = [Security.SecurityElement]::Escape($Candidate)
$escapedOutput = [Security.SecurityElement]::Escape($Output)
# Sandbox receives the distribution read-only. Its only writable host mount
# is the new evidence folder. Network is disabled by the sandbox configuration.
$runner = @'
$ErrorActionPreference = "Stop"
try {
    $source = "C:\Candidate"
    $local = "C:\MediaIntelligence-Candidate"
    $expected = "__MANIFEST_SHA__"
    if ((Get-FileHash "$source\manifest.json" -Algorithm SHA256).Hash -ne $expected) { throw "Candidate manifest changed." }
    Copy-Item "$source\payload" $local -Recurse
    $manifest = Get-Content "$source\manifest.json" -Raw | ConvertFrom-Json
    foreach ($file in $manifest.files) {
        $target = Join-Path $local $file.path
        if ((Get-Item -LiteralPath $target).Length -ne $file.bytes -or (Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash -ne $file.sha256) { throw "Relocated package verification failed." }
    }
    $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
    $env:HF_HUB_OFFLINE = "1"
    $env:TRANSFORMERS_OFFLINE = "1"
    & "$local\runtime\python\python.exe" -I -B "$source\qualify_offline_scan.py" --payload $local --scratch "C:\ScanQualification" --report "C:\Evidence\scan-results.json" *> "C:\Evidence\scan.log"
    if ($LASTEXITCODE -ne 0) { throw "Offline Scan qualification failed." }
    $result = Get-Content "C:\Evidence\scan-results.json" -Raw | ConvertFrom-Json
    if ($result.passed -ne $true) { throw "Offline Scan evidence incomplete." }
    [ordered]@{manifest_sha256=$expected; scan_passed=$true; sandbox_networking="Disabled"; scope="clean_windows_sandbox_scan"; release_authorized=$false} |
        ConvertTo-Json | Set-Content -Encoding UTF8 "C:\Evidence\sandbox-results.json"
} catch {
    $_ | Out-String | Set-Content "C:\Evidence\failure.txt"
    exit 1
}
'@
$runner = $runner.Replace("__MANIFEST_SHA__",$manifestHash)
$runner | Set-Content -LiteralPath (Join-Path $Output "run-qualification.ps1") -Encoding UTF8
$wsb = @"
<Configuration>
  <Networking>Disable</Networking>
  <VGpu>Disable</VGpu>
  <MappedFolders>
    <MappedFolder><HostFolder>$escapedCandidate</HostFolder><SandboxFolder>C:\Candidate</SandboxFolder><ReadOnly>true</ReadOnly></MappedFolder>
    <MappedFolder><HostFolder>$escapedOutput</HostFolder><SandboxFolder>C:\Evidence</SandboxFolder><ReadOnly>false</ReadOnly></MappedFolder>
  </MappedFolders>
  <LogonCommand><Command>powershell.exe -NoProfile -ExecutionPolicy Bypass -File C:\Evidence\run-qualification.ps1</Command></LogonCommand>
</Configuration>
"@
$file = Join-Path $Output "MediaIntelligence-Qualification.wsb"
$wsb | Set-Content -LiteralPath $file -Encoding UTF8
if ($Launch) {
    if (!(Get-Command WindowsSandbox.exe -ErrorAction SilentlyContinue)) { throw "Windows Sandbox is not installed." }
    Start-Process -FilePath $file
}
Write-Host "Sandbox configuration: $file"
Write-Host "Acceptance requires scan-results.json and sandbox-results.json; launching the sandbox is not a PASS."
