param(
    [Parameter(Mandatory=$true)][ValidateSet('arm64-perlin-windows','x64-perlin-uwp')][string]$Triplet,
    [Parameter(Mandatory=$true)][string]$InstallRoot,
    [string]$VcpkgRoot = $env:VCPKG_INSTALLATION_ROOT
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
if ($Triplet -eq 'x64-perlin-uwp') {
    # This entry point expects vcvarsall x64 store <SDK> to have run first.
    & python (Join-Path $root 'tools/ci/build_ffmpeg.py') --target uwp --arch x64 --cache $InstallRoot
    if ($LASTEXITCODE -ne 0) { throw "Pinned WindowsStore FFmpeg build failed ($LASTEXITCODE)" }
    return
}
if (!$VcpkgRoot) { $VcpkgRoot = $env:VCPKG_ROOT }
if (!$VcpkgRoot) { throw 'Set VCPKG_ROOT to a bootstrapped vcpkg installation.' }
$triplets = Join-Path $root 'packaging/xbox/triplets'
$prefix = Join-Path $InstallRoot $Triplet
# An existing SDK is reused only for the exact port, triplet and toolset.
$port = Get-Content (Join-Path $VcpkgRoot 'ports/ffmpeg/vcpkg.json') -Raw | ConvertFrom-Json
$portHash = (Get-FileHash (Join-Path $VcpkgRoot 'ports/ffmpeg/portfile.cmake')).Hash
$tripletHash = (Get-FileHash (Join-Path $triplets "$Triplet.cmake")).Hash
$stamp = "$($port.version)-$($port.'port-version')-$portHash-$tripletHash-$env:VCToolsVersion-$env:WindowsSDKVersion"
$marker = Join-Path $prefix 'perlin-ffmpeg-version.txt'
if ((Test-Path $marker) -and (Get-Content $marker -Raw).Trim() -eq $stamp -and (Test-Path (Join-Path $prefix 'include/libavcodec/avcodec.h'))) {
    Write-Host "FFmpeg SDK cache hit: $prefix"
    exit 0
}
# No x264/x265/aom/AV1 dependency builds. Use native codecs in libavcodec.
# WindowsStore gets the vcpkg port's AppContainer-specific configuration.
$spec = "ffmpeg[core,avcodec,avformat,swscale,swresample]:$Triplet"
& (Join-Path $VcpkgRoot 'vcpkg.exe') install $spec "--overlay-triplets=$triplets" "--x-install-root=$InstallRoot" --classic
if ($LASTEXITCODE -ne 0) {
    $code = $LASTEXITCODE
    # Print the actual error, not just the vcpkg wrapper failure.
    Get-ChildItem (Join-Path $VcpkgRoot 'buildtrees/ffmpeg') -Filter "build-$Triplet-rel-*.log" -ErrorAction SilentlyContinue | ForEach-Object {
        Write-Host "--- $($_.Name) ---"
        Get-Content -LiteralPath $_.FullName -Tail 100
    }
    throw "FFmpeg installation failed ($code)"
}
Set-Content -LiteralPath $marker -Value $stamp
