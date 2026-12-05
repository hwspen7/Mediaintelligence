param(
    [Parameter(Mandatory=$true)][string]$Root,
    [string]$BuildDirectory = "build/professional",
    [string]$QtRoot = "",
    [string]$OnnxRoot = "",
    [string]$HnswRoot = "",
    [string]$StageDirectory = "",
    [switch]$StageOnly
)
$ErrorActionPreference = "Stop"
$revision = "259647f0608545963fa235c5829cfd4db3d28acf"
$repository = (Resolve-Path (Join-Path $PSScriptRoot "../..")).Path
$Root = [IO.Path]::GetFullPath($Root)
$vcpkg = Join-Path $Root "vcpkg"
$manifest = Join-Path $Root "manifest"
$installed = Join-Path $Root "installed"
function Invoke-ProfessionalDesktopStage {
    param([string]$BuildDirectory,[string]$QtRoot,[string]$StageDirectory,[string]$Installed)
    $build = (Resolve-Path $BuildDirectory).Path
    $bin = Join-Path $build "Release"
    $QtRoot = (Resolve-Path $QtRoot).Path
    $StageDirectory = [IO.Path]::GetFullPath($StageDirectory)
    if (Test-Path $StageDirectory) { throw "Desktop staging directory must not exist" }
    New-Item -ItemType Directory -Path $StageDirectory | Out-Null
    foreach ($name in @("media_desktop.exe","media_quick_scan_worker.exe","media_cli.exe","media_bmp_worker.exe","media_video_worker.exe","media_library_review.exe","media_archive_review.exe","onnxruntime.dll","qt.conf")) {
        Copy-Item -LiteralPath (Join-Path $bin $name) -Destination $StageDirectory
    }
    $provider = Join-Path $bin "onnxruntime_providers_shared.dll"
    if (Test-Path $provider) { Copy-Item $provider $StageDirectory }
    $desktopExe = Join-Path $StageDirectory "media_desktop.exe"
    $plugins = Join-Path $StageDirectory "qt-plugins"
    $saved = @{}
    foreach ($name in @("PATH","QT_PLUGIN_PATH","QT_QPA_PLATFORM_PLUGIN_PATH","QT_QPA_PLATFORM","MEDIA_DESKTOP_PREVIEW_PARENT","MEDIA_DESKTOP_TEST_REPORT")) {
        $saved[$name] = [Environment]::GetEnvironmentVariable($name,"Process")
    }
    try {
        $env:PATH = (Join-Path $QtRoot "bin") + ";" + $saved["PATH"]
        Remove-Item Env:QT_PLUGIN_PATH,Env:QT_QPA_PLATFORM_PLUGIN_PATH -ErrorAction SilentlyContinue
        & (Join-Path $QtRoot "bin/windeployqt.exe") --release --no-translations --dir $StageDirectory --plugindir $plugins $desktopExe
        if ($LASTEXITCODE -ne 0) { throw "Qt deployment failed" }
        New-Item -ItemType Directory -Force -Path (Join-Path $plugins "platforms"),(Join-Path $plugins "sqldrivers") | Out-Null
        foreach ($plugin in @("platforms/qwindows.dll","platforms/qoffscreen.dll","sqldrivers/qsqlite.dll")) {
            Copy-Item -LiteralPath (Join-Path $QtRoot "plugins/$plugin") -Destination (Join-Path $plugins $plugin) -Force
        }
        $licenses = Join-Path $StageDirectory "licenses"
        New-Item -ItemType Directory -Path $licenses | Out-Null
        Copy-Item (Join-Path $build "licenses/libwebp-COPYING") $licenses
        Copy-Item (Join-Path $build "licenses/professional") $licenses -Recurse
        Copy-Item (Join-Path $Installed "vcpkg/status") (Join-Path $StageDirectory "vcpkg-status.txt")
        Set-Content -LiteralPath (Join-Path $StageDirectory "QUALIFICATION-ONLY.txt") -Encoding utf8 -Value "Not a distributable release. Signature, license/relink review and same-build media qualification required."
        # Verify without resolving Qt or media DLLs from the build or SDK tree.
        $env:PATH = "$StageDirectory;$env:SystemRoot\System32;$env:SystemRoot"
        $env:QT_QPA_PLATFORM = "offscreen"
        $env:QT_PLUGIN_PATH = $plugins
        $env:QT_QPA_PLATFORM_PLUGIN_PATH = Join-Path $plugins "platforms"
        $preview = Join-Path $StageDirectory "qualification-preview"
        New-Item -ItemType Directory -Path $preview | Out-Null
        $env:MEDIA_DESKTOP_PREVIEW_PARENT = $preview
        $env:MEDIA_DESKTOP_TEST_REPORT = Join-Path $StageDirectory "self-test.txt"
        foreach ($mode in @("smoke","self-test","business-self-test")) {
            $stdout = Join-Path $StageDirectory "$mode.stdout.log"
            $stderr = Join-Path $StageDirectory "$mode.stderr.log"
            # Retain the actual process handle, including for short-lived GUI
            # applications. Start-Process -PassThru can lose the exit status.
            $start = New-Object System.Diagnostics.ProcessStartInfo
            $start.FileName = $desktopExe
            $start.Arguments = "--$mode"
            $start.WorkingDirectory = $StageDirectory
            $start.UseShellExecute = $false
            $start.RedirectStandardOutput = $true
            $start.RedirectStandardError = $true
            $p = New-Object System.Diagnostics.Process
            $p.StartInfo = $start
            try {
                if (-not $p.Start()) { throw "Staged desktop $mode did not start" }
                $handle = $p.Handle
                $outTask = $p.StandardOutput.ReadToEndAsync()
                $errTask = $p.StandardError.ReadToEndAsync()
                $timeout = if ($mode -eq "business-self-test") { 120000 } else { 60000 }
                $finished = $p.WaitForExit($timeout)
                if (-not $finished) {
                    & "$env:SystemRoot\System32\taskkill.exe" /PID $p.Id /T /F | Out-Host
                    if (-not $p.WaitForExit(5000)) { throw "Staged desktop $mode termination failed" }
                }
                $code = $p.ExitCode
                if (-not [System.Threading.Tasks.Task]::WaitAll([System.Threading.Tasks.Task[]]@($outTask,$errTask),5000)) {
                    throw "Staged desktop $mode output drain timeout"
                }
                [IO.File]::WriteAllText($stdout,$outTask.Result)
                [IO.File]::WriteAllText($stderr,$errTask.Result)
                Get-Content -LiteralPath $stdout,$stderr
                if (Test-Path $env:MEDIA_DESKTOP_TEST_REPORT) { Get-Content -LiteralPath $env:MEDIA_DESKTOP_TEST_REPORT }
                if (-not $finished) { throw "Staged desktop $mode timeout" }
                if ($code -ne 0) { throw "Staged desktop $mode failed: $code" }
                Write-Host "Staged desktop ${mode}: exit=$code"
            } finally {
                $p.Dispose()
            }
        }
        if (-not (Test-Path $env:MEDIA_DESKTOP_TEST_REPORT)) { throw "Staged desktop self-test evidence missing" }
        Write-Host "STAGED PROFESSIONAL DESKTOP: PASS"
    } finally {
        foreach ($name in $saved.Keys) { [Environment]::SetEnvironmentVariable($name,$saved[$name],"Process") }
    }
}

if ($StageOnly) {
    if (-not $QtRoot -or -not $StageDirectory) { throw "Stage-only qualification requires explicit Qt and staging roots" }
    Invoke-ProfessionalDesktopStage -BuildDirectory $BuildDirectory -QtRoot $QtRoot -StageDirectory $StageDirectory -Installed $installed
    return
}
New-Item -ItemType Directory -Force -Path $vcpkg,$manifest | Out-Null
if (-not (Test-Path (Join-Path $vcpkg ".git"))) {
    git init $vcpkg
    if ($LASTEXITCODE -ne 0) { throw "vcpkg init failed" }
    git -C $vcpkg fetch --depth=1 https://github.com/microsoft/vcpkg.git $revision
    if ($LASTEXITCODE -ne 0) { throw "vcpkg fetch failed" }
    git -C $vcpkg checkout --detach FETCH_HEAD
    if ($LASTEXITCODE -ne 0) { throw "vcpkg checkout failed" }
}
if ((git -C $vcpkg rev-parse HEAD) -ne $revision) { throw "vcpkg revision mismatch" }
if ($LASTEXITCODE -ne 0) { throw "vcpkg revision inspection failed" }
if (git -C $vcpkg status --porcelain --untracked-files=no) { throw "Modified vcpkg source checkout" }
Copy-Item (Join-Path $PSScriptRoot "professional-vcpkg.json") (Join-Path $manifest "vcpkg.json") -Force
& (Join-Path $vcpkg "bootstrap-vcpkg.bat") -disableMetrics
if ($LASTEXITCODE -ne 0) { throw "vcpkg bootstrap failed" }
& (Join-Path $vcpkg "vcpkg.exe") install --triplet=x64-windows-static --host-triplet=x64-windows "--x-manifest-root=$manifest" "--x-install-root=$installed"
if ($LASTEXITCODE -ne 0) { throw "Professional dependency build failed" }
# Verify the actual pinned static SDK before configuring any worker.
$ffmpeg = Get-ChildItem -LiteralPath (Join-Path $installed "x64-windows-static/tools/ffmpeg") -Filter ffmpeg.exe -File -Recurse | Select-Object -First 1
if (-not $ffmpeg) { throw "Pinned FFmpeg executable missing" }
$decoders = (& $ffmpeg.FullName -hide_banner -decoders | Out-String)
if ($LASTEXITCODE -ne 0) { throw "Pinned FFmpeg decoder inspection failed" }
foreach ($codec in @("png","bmp","jpeg2000","targa","pbm","pgm","ppm","pam")) {
    if ($decoders -notmatch ("(?m)^\s*V\S{5}\s+" + [regex]::Escape($codec) + "\s")) {
        throw "Pinned FFmpeg SDK missing required software decoder: $codec"
    }
}
Write-Host "Pinned FFmpeg still decoder inventory: PASS"
$toolchain = Join-Path $vcpkg "scripts/buildsystems/vcpkg.cmake"
$desktop = $QtRoot -or $StageDirectory
$desktopArgs = @()
if ($OnnxRoot -or $HnswRoot) {
    if (-not $OnnxRoot -or -not $HnswRoot) { throw "AI requires explicit ONNX and HNSW roots" }
    $OnnxRoot = (Resolve-Path $OnnxRoot).Path
    $HnswRoot = (Resolve-Path $HnswRoot).Path
    if ((git -C $HnswRoot rev-parse HEAD) -ne "3f3429661187e4c24a490a0f148fc6bc89042b3d") { throw "HNSW revision mismatch" }
    if (git -C $HnswRoot status --porcelain --untracked-files=no) { throw "Modified HNSW checkout" }
    $desktopArgs = @("-DMEDIA_ONNX_ROOT=$OnnxRoot", "-DMEDIA_HNSW_ROOT=$HnswRoot")
}
if ($desktop) {
    if (-not $QtRoot -or -not $OnnxRoot -or -not $HnswRoot -or -not $StageDirectory) { throw "Desktop requires explicit Qt, ONNX, HNSW and staging roots" }
    $QtRoot = (Resolve-Path $QtRoot).Path
    $StageDirectory = [IO.Path]::GetFullPath($StageDirectory)
    if (Test-Path $StageDirectory) { throw "Desktop staging directory must not exist" }
    if (-not (Test-Path (Join-Path $QtRoot "bin/windeployqt.exe"))) { throw "Qt deploy tool unavailable" }
    $desktopArgs += @("-DMEDIA_BUILD_QT=ON", "-DCMAKE_PREFIX_PATH=$QtRoot")
}
cmake -S $repository -B $BuildDirectory -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release "-DCMAKE_TOOLCHAIN_FILE=$toolchain" -DVCPKG_MANIFEST_MODE=OFF "-DVCPKG_INSTALLED_DIR=$installed" -DVCPKG_TARGET_TRIPLET=x64-windows-static "-DMEDIA_PROFESSIONAL_VCPKG_ROOT=$vcpkg" -DMEDIA_PROFESSIONAL_CODECS=ON @desktopArgs
if ($LASTEXITCODE -ne 0) { throw "Professional configure failed" }
cmake --build $BuildDirectory --config Release --parallel 4
if ($LASTEXITCODE -ne 0) { throw "Professional build failed" }

if ($desktop) {
    cmake --build $BuildDirectory --config Release --target media_desktop --parallel 4
    if ($LASTEXITCODE -ne 0) { throw "Professional desktop build failed" }
    $bin = Join-Path (Resolve-Path $BuildDirectory).Path "Release"
    $env:PATH = (Join-Path $QtRoot "bin") + ";" + $env:PATH
    ctest --test-dir $BuildDirectory -C Release -R "^(desktop_smoke|desktop_review_self_test|desktop_business_self_test|desktop_thumbnail_self_test)$" --no-tests=error --output-on-failure
    if ($LASTEXITCODE -ne 0) { throw "Desktop self-test failed" }
    Invoke-ProfessionalDesktopStage -BuildDirectory $BuildDirectory -QtRoot $QtRoot -StageDirectory $StageDirectory -Installed $installed
}
