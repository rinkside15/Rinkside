# Fetch the official prebuilt SDL3 (MSVC "devel" package) for the stream client
# (tools/streamclient). The SDK's own SDL3 is input-only (no video), so the
# client links this one and ships SDL3.dll beside nhlstream.exe.
#
# Usage: powershell -File tools\fetch_sdl3.ps1   (from the repo root; idempotent)
param([string]$Version = "3.4.18")
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$dest = Join-Path $root "third_party\SDL3-VC"
if (Test-Path (Join-Path $dest "include\SDL3\SDL.h")) {
    Write-Host "[sdl3] already present at $dest"
    return
}
$zip = Join-Path $env:TEMP "SDL3-devel-$Version-VC.zip"
$url = "https://github.com/libsdl-org/SDL/releases/download/release-$Version/SDL3-devel-$Version-VC.zip"
Write-Host "[sdl3] downloading $url"
Invoke-WebRequest -Uri $url -OutFile $zip -UseBasicParsing
$tmp = Join-Path $env:TEMP "SDL3-VC-extract"
Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
Expand-Archive -Path $zip -DestinationPath $tmp
# The archive holds a single SDL3-<version>\ folder.
$inner = Get-ChildItem $tmp -Directory | Select-Object -First 1
New-Item -ItemType Directory -Force (Split-Path $dest) | Out-Null
Move-Item $inner.FullName $dest
Remove-Item -Recurse -Force $tmp, $zip
Write-Host "[sdl3] SDL3 $Version at $dest"
