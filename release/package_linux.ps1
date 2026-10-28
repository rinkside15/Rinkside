# Package RinkSide for Linux: the Windows release's payload (the game is a
# Windows program; on Linux it runs through Proton or wine) with the Linux
# launcher and installer from tools/rinkside-rs, as a .tar.gz.
#
# Inputs:
#   -Stage     the unpacked Windows release (release\package_online.ps1 -Rust)
#              default out\release\RinkSide-<Version>
#   -LinuxBin  the Linux programs (tools\rinkside-rs\build.ps1 -Linux)
#   -Distro    the WSL distribution that builds the archive (default: WSL's default)
#
#   powershell -ExecutionPolicy Bypass -File release\package_linux.ps1 -Version 0.9.0
#
# Output: out\release\RinkSide-<Version>-linux.tar.gz (served as
# /updates/download/RinkSide-linux.tar.gz) and out\release\rinkside-setup-linux.
param(
    [Parameter(Mandatory = $true)][string]$Version,
    [string]$Stage = "",
    [string]$LinuxBin = "tools\rinkside-rs\target\linux",
    [string]$OutDir = "out\release",
    [string]$Distro = ""
)
$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
function Resolve-RepoPath($p) { if ([IO.Path]::IsPathRooted($p)) { $p } else { Join-Path $repo $p } }
if (-not $Stage) { $Stage = "out\release\RinkSide-$Version" }
$Stage = Resolve-RepoPath $Stage; $bin = Resolve-RepoPath $LinuxBin; $out = Resolve-RepoPath $OutDir
function Need($path) {
    if (-not (Test-Path $path)) { throw "missing: $path" }
    $path
}
Need (Join-Path $Stage "payload\manifest.toml") | Out-Null
foreach ($f in "rinkside", "nhl-legacy-builder", "rinkside-setup") { Need (Join-Path $bin $f) | Out-Null }

$name = "RinkSide-$Version-linux"
$linuxStage = Join-Path $out $name
Remove-Item -Recurse -Force $linuxStage -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $linuxStage | Out-Null

# Everything but the Windows launcher and installer (and their runtime DLLs).
$windowsOnly = @("RinkSide.exe", "NHL Legacy Online.exe", "nhl-legacy-builder.exe", "SDL3.dll", "SDL3-LICENSE.txt",
                 "rexruntime.dll", "amd_fidelityfx_vk.dll")
foreach ($item in Get-ChildItem $Stage) {
    if ($windowsOnly -contains $item.Name) { continue }
    Copy-Item -Recurse $item.FullName $linuxStage
}
Copy-Item (Join-Path $bin "rinkside") $linuxStage
Copy-Item (Join-Path $bin "nhl-legacy-builder") $linuxStage
Copy-Item (Need (Join-Path $PSScriptRoot "README.linux.txt")) (Join-Path $linuxStage "README.txt") -Force

# The archive is made in WSL, from a private copy, so the programs keep their
# executable bit and the files their normal modes.
function To-Wsl($p) { "/mnt/" + $p.Substring(0, 1).ToLower() + $p.Substring(2).Replace('\', '/') }
$tarWin = Join-Path $out "$name.tar.gz"
Remove-Item $tarWin -ErrorAction SilentlyContinue
$script = "set -e; work=`$(mktemp -d); cp -r '$(To-Wsl $linuxStage)' `"`$work/$name`"; cd `"`$work`"; " +
          "find '$name' -type d -exec chmod 755 {} +; find '$name' -type f -exec chmod 644 {} +; " +
          "chmod 755 '$name/rinkside' '$name/nhl-legacy-builder'; " +
          "tar -czf '$(To-Wsl $tarWin)' --owner=0 --group=0 '$name'; rm -rf `"`$work`""
$wslArgs = @()
if ($Distro) { $wslArgs += @("-d", $Distro) }
wsl @wslArgs -- bash -lc $script
if ($LASTEXITCODE -ne 0) { throw "making the archive in WSL failed" }
Copy-Item (Join-Path $bin "rinkside-setup") (Join-Path $out "rinkside-setup-linux") -Force
$size = [math]::Round((Get-Item $tarWin).Length / 1MB)
Write-Host "Packaged $tarWin ($size MB) and rinkside-setup-linux"
