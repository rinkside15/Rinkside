# Same-PC lockstep netplay test: launches a host and a guest instance of the dev
# build talking over 127.0.0.1, each with its own user-data + cache dirs so the
# two don't share saves. Watch the logs for "[netplay] DESYNC" / "in sync".
#
# Usage (from the repo root):
#   powershell -ExecutionPolicy Bypass -File scripts\_netplay_local.ps1 -GameRoot "C:\...\NHL Legacy\game"
#   -Delay <frames>     input delay (default 3)
#   -HashEvery <n>      desync check period in frames (default 60)
#   -Dump               also write per-page hash dumps on every check
#   -Raw <ranges>       raw byte dumps of hex ranges, e.g. 839A0000-83E00000
#   -Clock <mode>       virtual guest clock: quantized (default) | strict | loose | off
#   -Fps <n>            frames per second of virtual guest time (default 30)
#   -Record <file>      host records its controller input per frame to <file>
#   -Replay <file>      host feeds a recording instead of the controller
#   -PollLog            log every guest pad poll (netplay_polls_<side>.txt)
#   -ShotEvery <n>      save the game's own frame every n frames (netplay_shot_*.png)
#   -HashFrom/-HashTo   only run desync checks (and dumps) inside this frame window
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [int]$Port = 47700,
    [int]$Delay = 3,
    [int]$HashEvery = 60,
    [switch]$Dump,
    [string]$Raw = "",
    [ValidateSet("quantized", "strict", "loose", "off")][string]$Clock = "quantized",
    [int]$Fps = 30,
    [string]$Record = "",
    [string]$Replay = "",
    [switch]$PollLog,
    [int]$ShotEvery = 0,
    [int]$HashFrom = 0,
    [long]$HashTo = 4294967295
)
if (-not $env:NHL_MUTE) { $env:NHL_MUTE = "1" }   # test copies stay silent (NHL_MUTE=0 to hear them)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$exePath = Join-Path $repo $Exe
if (-not (Test-Path $exePath)) { throw "dev build not found: $exePath (run scripts\build\_game_ffx_build.bat)" }
$runRoot = Join-Path $repo "out\netplay-local"

foreach ($side in @("host", "guest")) {
    $dir = Join-Path $runRoot $side
    New-Item -ItemType Directory -Force (Join-Path $dir "user"), (Join-Path $dir "cache") | Out-Null
    $env:NHL_VK_BACKEND = "1"
    $env:NHL_NETPLAY = if ($side -eq "host") { "host" } else { "join:127.0.0.1" }
    $env:NHL_NETPLAY_PORT = "$Port"
    $env:NHL_NETPLAY_DELAY = "$Delay"
    $env:NHL_NETPLAY_HASH_EVERY = "$HashEvery"
    $env:NHL_NETPLAY_CLOCK = $Clock
    $env:NHL_NETPLAY_FPS = "$Fps"
    # One physical controller (or a recording) drives the host; the guest
    # sends an idle pad.
    Remove-Item Env:NHL_NETPLAY_PAD, Env:NHL_NETPLAY_RECORD, Env:NHL_NETPLAY_POLL_LOG -ErrorAction SilentlyContinue
    if ($side -eq "guest") {
        $env:NHL_NETPLAY_PAD = "none"
    } else {
        if ($Replay) { $env:NHL_NETPLAY_PAD = "replay:$((Resolve-Path $Replay).Path)" }
        if ($Record) { $env:NHL_NETPLAY_RECORD = [IO.Path]::GetFullPath($Record) }
    }
    if ($PollLog) { $env:NHL_NETPLAY_POLL_LOG = "1" }
    $env:NHL_NETPLAY_SHOT_EVERY = "$ShotEvery"
    $env:NHL_NETPLAY_HASH_FROM = "$HashFrom"
    $env:NHL_NETPLAY_HASH_TO = "$HashTo"
    if ($Raw) { $env:NHL_NETPLAY_RAW = $Raw } else { Remove-Item Env:NHL_NETPLAY_RAW -ErrorAction SilentlyContinue }
    if ($Dump) { $env:NHL_NETPLAY_DUMP = "1" } else { Remove-Item Env:NHL_NETPLAY_DUMP -ErrorAction SilentlyContinue }
    Start-Process -FilePath $exePath -WorkingDirectory $dir -ArgumentList @(
        "--game_data_root", "`"$GameRoot`"",
        "--user_data_root", "`"$(Join-Path $dir 'user')`"",
        "--cache_root", "`"$(Join-Path $dir 'cache')`"",
        "--log_file", "`"$(Join-Path $dir "nhllegacy_$side.log")`""
    )
    Write-Host "[netplay-local] started $side (cwd $dir)"
}
Write-Host "Logs / desync dumps land in $runRoot\{host,guest}."
