# Builds and publishes a release (the self-hosted runner runs this from
# .github/workflows/release.yml; it also works by hand):
#   1. links the build inputs git does not hold (generated\ recompiled code,
#      third_party\ SDK build) from the development tree,
#   2. builds the optimized game and the Rust launcher (incremental after the first run),
#   3. packages the release, publishes it as the launchers' update, and puts the
#      install zip on the server (https://<server>/updates/download/).
#
#   powershell -ExecutionPolicy Bypass -File scripts\release.ps1 -Version 0.8.6
#     -NoTextureOverrides  build without the private tdb-rx2-ffi lib (RX2FFI_LIB): the release then
#                          ignores players' loose .dds texture overrides. Only by choice: without it a
#                          release refuses to build when the lib is missing.
# Settings (environment, e.g. the runner's .env file):
#   NHL_DEV_TREE      the development checkout holding generated\ and third_party\
#   NHL_BASE_PAYLOAD  an earlier release's payload\ (extractor, ffmpeg, tunables schema)
#   NHL_SERVER_URL    the server players use (https://<server>; required)
#   NHL_PROD_SSH      the server's SSH target for publishing (user@host; publish_update.ps1)
#   NHL_PROD_KEY      its SSH key file (optional: none = the SSH config's)
param(
    [Parameter(Mandatory = $true)][string]$Version,
    [switch]$NoPublish,
    [switch]$NoTextureOverrides
)
$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
Set-Location $repo
$dev = $env:NHL_DEV_TREE
$base = $env:NHL_BASE_PAYLOAD
$server = $env:NHL_SERVER_URL
if (-not $server) { throw "NHL_SERVER_URL must name the server players use (https://<server>)" }
if (-not $NoPublish -and -not $env:NHL_PROD_SSH) { throw "NHL_PROD_SSH must name the server's SSH target (user@host) to publish" }
if (-not $dev -or -not (Test-Path "$dev\generated")) { throw "NHL_DEV_TREE must point at a checkout with generated\ and third_party\" }
if (-not $base -or -not (Test-Path "$base\manifest.toml")) { throw "NHL_BASE_PAYLOAD must point at a release payload\ folder" }
if ($Version -notmatch '^\d+\.\d+\.\d+$') { throw "version must look like 0.8.6" }

function Step($name) { Write-Host "`n=== $name ===" }

Step "Link build inputs from $dev"
foreach ($d in "generated", "third_party") {
    if (-not (Test-Path "$repo\$d")) {
        if ([IO.Path]::GetFullPath($repo) -eq [IO.Path]::GetFullPath($dev)) { throw "$d is missing in the development tree" }
        New-Item -ItemType Junction -Path "$repo\$d" -Target "$dev\$d" | Out-Null
    }
}

Step "Build the optimized game"
$opt = "$repo\out\build\win-amd64-vk-opt"
$env:Path = [Environment]::GetEnvironmentVariable('Path', 'Machine') + ';' + [Environment]::GetEnvironmentVariable('Path', 'User')
# Configured every time with tdb-rx2-ffi required (a release without it ignores players' loose
# .dds textures), so a build dir configured for testing without it never ships by accident.
# -NoTextureOverrides: without it, by choice (a lib the build dir still finds is used anyway).
if ($NoTextureOverrides) {
    Write-Warning "release without tdb-rx2-ffi: players' loose .dds texture overrides are ignored"
    $env:RX2FFI_REQUIRE = 'OFF'
} else {
    $env:RX2FFI_REQUIRE = 'ON'
}
$conf = cmd /c "scripts\_build_vk_opt.bat configure 2>&1"
if (-not ($conf -match 'CONFIGURE_EXIT=0')) {
    $conf | Select-Object -Last 15
    throw "configure failed (a release needs RX2FFI_LIB = the path of tdb_rx2_ffi.lib, or -NoTextureOverrides to ship without loose .dds texture overrides)"
}
# Errors are merged inside cmd: Windows PowerShell turns a native program's stderr
# (a CMake warning) into a terminating error under ErrorActionPreference Stop.
$log = cmd /c "scripts\_build_vk_opt.bat 2>&1"
$log | Select-Object -Last 15
if (-not ($log -match 'BUILD_EXIT=0')) { throw "game build failed" }

Step "Build the launcher"
# The launcher, installer (nhl-legacy-builder) and setup, from their own repository at the
# commit release\launcher.ref pins (needs rustup and git).
$launcher = & "$repo\scripts\fetch_launcher.ps1" -Build | Select-Object -Last 1
if (-not $launcher) { throw "launcher build failed" }

Step "Package $Version"
# Only the newest release is kept on this PC (each is a few hundred MB).
Get-ChildItem "$repo\out\release" -ErrorAction SilentlyContinue |
    Where-Object { $_.Name -notlike "RinkSide-$Version*" } | Remove-Item -Recurse -Force
& "$repo\release\package_online.ps1" -Version $Version -OptBuild $opt -DevBuild $opt -BasePayload $base -Server $server -Rust `
    -RustBuild "$launcher\target\release"
if ($NoPublish) { Write-Host "Packaged only (-NoPublish)."; return }

Step "Publish the update"
& "$repo\tools\deploy\publish_update.ps1" -Version $Version -Zip "$repo\out\release\RinkSide-$Version.zip" -Setup "$repo\out\release\RinkSide-Setup.exe"
Remove-Item -Recurse -Force "$repo\out\updates" -ErrorAction SilentlyContinue  # the upload's staging copy
Write-Host "`nRelease $Version is live: launchers update on their next start;"
Write-Host "new players download $server/download (RinkSide-Setup.exe)"
