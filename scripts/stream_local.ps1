# Same-PC host-streaming test: starts the game as a stream host and the
# stream client connecting to it over 127.0.0.1. The client's controller (or
# keyboard) is player 2. With -Stats, the client writes stats.txt + frame.bmp
# into out\stream-local\client every 5 s.
#
#   powershell -ExecutionPolicy Bypass -File scripts\stream_local.ps1 -GameRoot "C:\...\NHL Legacy\game" [-Stats]
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [string]$BuildDir = "out\build\win-amd64-vk-ffx",
    [int]$Port = 47710,
    [int]$Kbps = 6000,
    [string]$Encoder = "",
    [switch]$Stats,
    [switch]$NoClient,
    [string[]]$ExtraArgs = @()  # passed to the game, e.g. --video_mode_refresh_rate 120
)
$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
$build = Join-Path $repo $BuildDir
$root = Join-Path $repo "out\stream-local"
foreach ($d in "host\user", "host\cache", "client") { New-Item -ItemType Directory -Force (Join-Path $root $d) | Out-Null }

Remove-Item Env:NHL_NETPLAY -ErrorAction SilentlyContinue
$env:NHL_VK_BACKEND = "1"
$env:NHL_STREAM = "host"
$env:NHL_STREAM_PORT = "$Port"
$env:NHL_STREAM_KBPS = "$Kbps"
if ($Encoder) { $env:NHL_STREAM_ENCODER = $Encoder } else { Remove-Item Env:NHL_STREAM_ENCODER -ErrorAction SilentlyContinue }
$hostDir = Join-Path $root "host"
Start-Process -FilePath (Join-Path $build "nhllegacy.exe") -WorkingDirectory $hostDir -ArgumentList (@(
    "--game_data_root", "`"$GameRoot`"",
    "--user_data_root", "`"$(Join-Path $hostDir 'user')`"",
    "--cache_root", "`"$(Join-Path $hostDir 'cache')`"",
    "--log_file", "`"$(Join-Path $hostDir 'nhllegacy_host.log')`""
) + $ExtraArgs)
Remove-Item Env:NHL_STREAM -ErrorAction SilentlyContinue
Write-Host "[stream-local] host started"

if (-not $NoClient) {
    Start-Sleep 3
    $clientDir = Join-Path $root "client"
    if ($Stats) { $env:NHLSTREAM_STATS = $clientDir } else { Remove-Item Env:NHLSTREAM_STATS -ErrorAction SilentlyContinue }
    Start-Process -FilePath (Join-Path $build "nhlstream.exe") -WorkingDirectory $clientDir `
        -ArgumentList @("--host", "127.0.0.1", "--port", "$Port", "--name", "local-guest")
    Write-Host "[stream-local] client started"
}
