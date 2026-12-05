param(
    [Parameter(Mandatory=$true)][ValidateSet('x64-perlin-windows','arm64-perlin-windows','x64-perlin-uwp')][string]$Triplet,
    [Parameter(Mandatory=$true)][string]$InstallRoot
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$target = if ($Triplet -eq 'x64-perlin-uwp') { 'uwp' } else { 'windows' }
$arch = if ($Triplet -eq 'arm64-perlin-windows') { 'arm64' } else { 'x64' }
# Run from the corresponding MSVC developer command prompt. No vcpkg FFmpeg port.
$builder = Join-Path $root 'tools/ci/build_ffmpeg.py'
& python $builder --target $target --arch $arch --cache $InstallRoot
if ($LASTEXITCODE -ne 0) { throw "Pinned FFmpeg SDK build failed ($LASTEXITCODE)" }
& python $builder --target $target --arch $arch --cache $InstallRoot --print-prefix
if ($LASTEXITCODE -ne 0) { throw "Failed to resolve FFmpeg SDK prefix" }
