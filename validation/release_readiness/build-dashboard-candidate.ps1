[CmdletBinding()]
param(
    [string]$BuildDirectory = "build/professional-codec-qualification",
    [ValidateRange(1,64)][int]$Jobs = 8,
    [switch]$RunTests
)
$ErrorActionPreference = "Stop"
# Request English MSVC/MSBuild diagnostics to avoid localized console mojibake.
$env:VSLANG = "1033"
Set-Location (Resolve-Path (Join-Path $PSScriptRoot "../.."))
function Invoke-Checked {
    param([string]$Program,[string[]]$Arguments,[string]$Log)
    & $Program @Arguments 2>&1 | Tee-Object -FilePath $Log
    if ($LASTEXITCODE -ne 0) { throw "$Program failed ($LASTEXITCODE). Log: $Log" }
}
$branch = (& git branch --show-current | Out-String).Trim()
if ($LASTEXITCODE -ne 0 -or $branch -ne "integration/engine-qt") { throw "Checkout integration/engine-qt first." }
if (!(Test-Path (Join-Path $BuildDirectory "CMakeCache.txt"))) {
    throw "Existing professional-codec CMake configuration required; provision the SDKs with infrastructure/dependencies/build_professional_sdk.ps1 first."
}
$revision = (& git rev-parse HEAD | Out-String).Trim()
if ($LASTEXITCODE -ne 0) { throw "Cannot determine revision." }
$evidence = Join-Path $BuildDirectory ("qualification-" + $revision.Substring(0,12) + "-" + (Get-Date -Format "yyyyMMdd-HHmmss"))
New-Item -ItemType Directory -Path $evidence -Force | Out-Null
$evidence = (Resolve-Path $evidence).Path
$revision | Set-Content (Join-Path $evidence "commit.txt")
Invoke-Checked "cmake" @("-S",".","-B",$BuildDirectory,"-DBUILD_TESTING=ON","-DMEDIA_BUILD_QT=ON","-DMEDIA_PROFESSIONAL_CODECS=ON","-DMEDIA_REQUIRE_GO_SCHEDULER=ON") (Join-Path $evidence "configure.log")
Invoke-Checked "cmake" @("--build",$BuildDirectory,"--config","Release","--parallel","$Jobs") (Join-Path $evidence "build.log")
$exe = Join-Path $BuildDirectory "Release/media_desktop.exe"
if (!(Test-Path $exe)) { throw "Production desktop executable missing: $exe" }
if (!(Test-Path (Join-Path $BuildDirectory "Release/media_dashboard_scheduler.exe"))) { throw "Go scheduler deployment missing." }
Write-Host "Build complete: $exe (Go scheduler deployed)"
if ($RunTests) {
    $inventory = & ctest --test-dir $BuildDirectory -C Release --show-only=json-v1
    if ($LASTEXITCODE -ne 0) { throw "CTest inventory failed." }
    $inventory | Set-Content -Encoding UTF8 (Join-Path $evidence "ctest-inventory.json")
    Invoke-Checked "ctest" @("--test-dir",$BuildDirectory,"-C","Release","--no-tests=error","--output-on-failure","--output-junit",(Join-Path $evidence "ctest-results.xml")) (Join-Path $evidence "ctest.log")
    $cases = @((($inventory | Out-String | ConvertFrom-Json).tests) | Where-Object { $_.name -match '^dashboard_e2e_\d\d_' })
    $ids = @($cases | ForEach-Object { ($_.name -split '_')[2] } | Sort-Object -Unique)
    $missing = @(1..22 | ForEach-Object { "{0:D2}" -f $_ } | Where-Object { $_ -notin $ids })
    if ($missing.Count -gt 0) {
        $missing | Set-Content (Join-Path $evidence "missing-dashboard-e2e.txt")
        throw ("Configured dashboard acceptance incomplete; missing IDs: " + ($missing -join ", "))
    }
    Write-Host "Configured tests passed. Original 30-case identity reconciliation and actual operation evidence still required."
}
Write-Host "Evidence: $evidence"
