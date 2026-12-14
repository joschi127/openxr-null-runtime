param(
    [string] $Version = '0.2.0'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

$cmake = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin'
if (Test-Path -LiteralPath $cmake) {
    $env:PATH = "$cmake;$env:PATH"
}

foreach ($arch in @('x64', 'x86')) {
    "== Configure & Build $arch =="
    cmake --preset $arch
    if ($LASTEXITCODE) { throw "Configure failed for $arch" }
    cmake --build --preset "$arch-release" -- /m /v:minimal
    if ($LASTEXITCODE) { throw "Build failed for $arch" }
    "== Test $arch =="
    ctest --preset "$arch-release"
    if ($LASTEXITCODE) { throw "Tests failed for $arch" }
}

$pkgName = "openxr-null-runtime-v$Version-windows"
$stage = Join-Path $root "dist\$pkgName"
$zip = Join-Path $root "dist\$pkgName.zip"

if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip -Force }

New-Item -ItemType Directory -Force -Path "$stage\x64", "$stage\x86" | Out-Null

foreach ($arch in @('x64', 'x86')) {
    $binDir = Join-Path $root "build\$arch\Release"
    Copy-Item -LiteralPath (Join-Path $binDir 'openxr_null_runtime.dll') -Destination "$stage\$arch\" -Force
    Copy-Item -LiteralPath (Join-Path $binDir 'openxr_null_runtime.json') -Destination "$stage\$arch\" -Force
    Copy-Item -LiteralPath (Join-Path $binDir 'loader_probe.exe') -Destination "$stage\$arch\" -Force
}

Copy-Item -LiteralPath (Join-Path $root 'README.md') -Destination $stage -Force
Copy-Item -LiteralPath (Join-Path $root 'LICENSE') -Destination $stage -Force
Copy-Item -LiteralPath (Join-Path $root 'external\openxr\LICENSE') -Destination (Join-Path $stage 'LICENSE-openxr.txt') -Force
Copy-Item -LiteralPath (Join-Path $root 'external\vulkan\LICENSE.md') -Destination (Join-Path $stage 'LICENSE-vulkan.md') -Force

Compress-Archive -Path "$stage\*" -DestinationPath $zip -Force

$hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $zip).Hash
"$hash  $pkgName.zip" | Set-Content -Path (Join-Path $root "dist\$pkgName.sha256.txt") -Encoding ASCII

"Packaged: $zip"
"SHA-256:  $hash"
