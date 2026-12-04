param(
    [Parameter(Mandatory=$true)][string]$Root,
    [string]$BuildDirectory = "build/professional",
    [string]$QtRoot = "",
    [string]$OnnxRoot = "",
    [string]$HnswRoot = "",
    [string]$StageDirectory = ""
)
$ErrorActionPreference = "Stop"
$revision = "259647f0608545963fa235c5829cfd4db3d28acf"
$repository = (Resolve-Path (Join-Path $PSScriptRoot "../..")).Path
$Root = [IO.Path]::GetFullPath($Root)
$vcpkg = Join-Path $Root "vcpkg"
$manifest = Join-Path $Root "manifest"
$installed = Join-Path $Root "installed"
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
    ctest --test-dir $BuildDirectory -C Release -R "^(desktop_smoke|desktop_review_self_test)$" --no-tests=error --output-on-failure
    if ($LASTEXITCODE -ne 0) { throw "Desktop self-test failed" }
    New-Item -ItemType Directory -Path $StageDirectory | Out-Null
    foreach ($name in @("media_desktop.exe","media_cli.exe","media_bmp_worker.exe","media_video_worker.exe","media_library_review.exe","media_archive_review.exe","onnxruntime.dll")) {
        Copy-Item (Join-Path $bin $name) $StageDirectory
    }
    $provider = Join-Path $bin "onnxruntime_providers_shared.dll"
    if (Test-Path $provider) { Copy-Item $provider $StageDirectory }
    $desktopExe = Join-Path $StageDirectory "media_desktop.exe"
    & (Join-Path $QtRoot "bin/windeployqt.exe") --release --no-translations --dir $StageDirectory $desktopExe
    if ($LASTEXITCODE -ne 0) { throw "Qt deployment failed" }
    $licenses = Join-Path $StageDirectory "licenses"
    New-Item -ItemType Directory -Path $licenses | Out-Null
    Copy-Item (Join-Path (Resolve-Path $BuildDirectory).Path "licenses/libwebp-COPYING") $licenses
    Copy-Item (Join-Path (Resolve-Path $BuildDirectory).Path "licenses/professional") $licenses -Recurse
    Copy-Item (Join-Path $installed "vcpkg/status") (Join-Path $StageDirectory "vcpkg-status.txt")
    # This stage is deliberately a qualification candidate. The existing
    # trusted installation gate must not accept it as a signed release.
    Set-Content -LiteralPath (Join-Path $StageDirectory "QUALIFICATION-ONLY.txt") -Encoding utf8 -Value "Not a distributable release. Signature, license/relink review and same-build media qualification required."
    $p = Start-Process -FilePath $desktopExe -ArgumentList "--self-test" -WorkingDirectory $StageDirectory -PassThru
    if (-not $p.WaitForExit(60000)) { $p.Kill(); throw "Staged desktop self-test timeout" }
    if ($p.ExitCode -ne 0) { throw "Staged desktop self-test failed" }
}
