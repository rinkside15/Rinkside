# Package RinkSide for Linux: the Windows release's payload (the game is a
# Windows program; on Linux it runs through Proton or wine) with the Linux
# launcher and installer from tools/rinkside-rs, as a .tar.gz. The launcher is
# the Tauri one as an AppImage, named rinkside.
#
# Inputs:
#   -Stage     the unpacked Windows release (release\package_online.ps1 -Rust)
#              default out\release\RinkSide-<Version>
#   -LinuxBin  the Linux programs (tools\rinkside-rs\build.ps1 -Linux: the
#              launcher AppImage, the installer and setup). The launcher
#              AppImage from CI (the rinkside-linux-appimage artifact) can be
#              copied over its rinkside instead.
#
#   powershell -ExecutionPolicy Bypass -File release\package_linux.ps1 -Version 0.9.0
#
# Output: out\release\RinkSide-<Version>-linux.tar.gz (served as
# /updates/download/RinkSide-linux.tar.gz) and out\release\rinkside-setup-linux.
param(
    [Parameter(Mandatory = $true)][string]$Version,
    [string]$Stage = "",
    [string]$LinuxBin = "tools\rinkside-rs\target\linux",
    [string]$OutDir = "out\release"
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
# The launcher and setup must be AppImages (ELF files with "AI", 2 at byte 8),
# not programs from an older build.
foreach ($f in "rinkside", "rinkside-setup") {
    $head = New-Object byte[] 11
    $fs = [IO.File]::OpenRead((Join-Path $bin $f))
    try { [void]$fs.Read($head, 0, 11) } finally { $fs.Close() }
    if ($head[1] -ne 0x45 -or $head[8] -ne 0x41 -or $head[9] -ne 0x49 -or $head[10] -ne 2) {
        throw "$bin\$f is not an AppImage: build it with tools\rinkside-rs\build.ps1 -Linux"
    }
}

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

# The archive sets the Linux file modes itself (the programs executable), so
# it needs no WSL.
$tarWin = Join-Path $out "$name.tar.gz"
Remove-Item $tarWin -ErrorAction SilentlyContinue
python (Join-Path $PSScriptRoot "linux_tar.py") $linuxStage $tarWin rinkside nhl-legacy-builder
if ($LASTEXITCODE -ne 0) { throw "making the archive failed" }
Copy-Item (Join-Path $bin "rinkside-setup") (Join-Path $out "rinkside-setup-linux") -Force
$size = [math]::Round((Get-Item $tarWin).Length / 1MB)
Write-Host "Packaged $tarWin ($size MB) and rinkside-setup-linux"
