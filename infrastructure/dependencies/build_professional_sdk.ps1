param(
    [Parameter(Mandatory=$true)][string]$Root,
    [string]$BuildDirectory = "build/professional"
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
$toolchain = Join-Path $vcpkg "scripts/buildsystems/vcpkg.cmake"
cmake -S $repository -B $BuildDirectory -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release "-DCMAKE_TOOLCHAIN_FILE=$toolchain" -DVCPKG_MANIFEST_MODE=OFF "-DVCPKG_INSTALLED_DIR=$installed" -DVCPKG_TARGET_TRIPLET=x64-windows-static "-DMEDIA_PROFESSIONAL_VCPKG_ROOT=$vcpkg" -DMEDIA_PROFESSIONAL_CODECS=ON
if ($LASTEXITCODE -ne 0) { throw "Professional configure failed" }
cmake --build $BuildDirectory --config Release --target media_cli media_bmp_worker media_video_worker media_exr_fixture media_native_flac_tests media_lcms_precision_tests --parallel 4
if ($LASTEXITCODE -ne 0) { throw "Professional worker build failed" }
