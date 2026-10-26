# Unattended gameplay benchmark: boots a build with a fresh profile, drives the
# menus into a CPU-vs-CPU Play Now game with the scripted pad (NHL_DEV_PAD,
# src/dev_pad.cpp), lets it play, then prints the frame-rate summary from
# tools/bench_fps.py.
#
# Usage (from the repo root):
#   powershell -ExecutionPolicy Bypass -File scripts\bench_playnow.ps1 -GameRoot "C:\Games\NHL Legacy\game"
#   -Exe <path>       build to measure (default: the optimized build)
#   -Seconds <n>      seconds of on-ice play to measure (default 180)
#   -FpsCap <n|-1>    NHL_FPS_CAP for the run (default -1 = uncapped)
#   -Tag <name>       run folder name under out\bench (default: timestamp)
#   -Env <k=v,...>    extra environment variables for A/B runs
#   -Cache <dir>      shader/pipeline cache dir to reuse across runs (default: a
#                     fresh one per run, so every pipeline compiles in play)
#
# Every run uses a new user-data dir, so the first-run prompts (gamer type,
# gameplay style, controls, favorite team, tutorial) always appear and the
# menu path is the same each time. Shots of the key screens land in the run
# folder for checking that the script really reached gameplay.
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [string]$Exe = "out\build\win-amd64-vk-opt\nhllegacy.exe",
    [int]$Seconds = 180,
    [int]$FpsCap = -1,
    [string]$Tag = "",
    [string]$Env = "",
    [string]$Cache = ""
)
$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
$exePath = if ([IO.Path]::IsPathRooted($Exe)) { $Exe } else { Join-Path $repo $Exe }
if (-not (Test-Path $exePath)) { throw "build not found: $exePath" }
if (-not $Tag) { $Tag = Get-Date -Format "yyyyMMdd-HHmmss" }
$run = Join-Path $repo "out\bench\$Tag"
if (Test-Path $run) { Remove-Item -Recurse -Force $run }
$cacheDir = if ($Cache) { [IO.Path]::GetFullPath($Cache) } else { Join-Path $run "cache" }
New-Item -ItemType Directory -Force (Join-Path $run "user"), $cacheDir | Out-Null
$pad = Join-Path $run "pad.txt"
$log = Join-Path $run "bench.log"

# Menu path for a fresh profile. Waits are generous: loading times vary.
$commands = @(
    "wait 45000", "shot 01_title", "START",
    "wait 8000", "A",           # gamer type
    "wait 8000", "A",           # gameplay style
    "wait 8000", "A",           # controller settings
    "wait 8000", "A",           # favorite team
    "wait 10000", "A",          # tutorial: No
    "wait 8000", "shot 02_main_menu", "A",   # Play
    "wait 5000", "A",           # Play Now
    "wait 8000", "shot 03_teams", "A",       # teams (pad in the middle = CPU vs CPU)
    "wait 10000", "A",          # jerseys
    "wait 20000", "A",          # Advance to Gameplay
    "wait 30000", "START",      # starting lineups
    "wait 15000", "A", "wait 2000", "A",     # skip the intro
    "wait 20000", "shot 04_gameplay", "mark ingame",
    "wait $($Seconds * 1000)", "shot 05_end", "mark done"
)
Set-Content -Path $pad -Value ($commands -join "`r`n")

Get-Process nhllegacy -ErrorAction SilentlyContinue | Stop-Process -Force
$env:NHL_VK_BACKEND = "1"
$env:NHL_FPS_CAP = "$FpsCap"
$env:NHL_DEV_PAD = $pad
foreach ($kv in ($Env -split "," | Where-Object { $_ })) {
    $k, $v = $kv -split "=", 2
    Set-Item -Path "Env:$k" -Value $v
}
$p = Start-Process -FilePath $exePath -WorkingDirectory $run -PassThru -ArgumentList @(
    "--game_data_root", "`"$GameRoot`"",
    "--user_data_root", "`"$(Join-Path $run 'user')`"",
    "--cache_root", "`"$cacheDir`"",
    "--log_file", "`"$log`""
)
Write-Host "[bench] running $Tag (pid $($p.Id)); about $([int](3 + $Seconds / 60)) minutes"
$deadline = (Get-Date).AddSeconds(240 + $Seconds + 120)
while (-not $p.HasExited -and (Get-Date) -lt $deadline) {
    Start-Sleep -Seconds 5
    if ((Test-Path $log) -and (Select-String -Path $log -Pattern "\[dev-pad\] mark done" -Quiet)) { break }
}
if (-not $p.HasExited) { $p.Kill() }
Start-Sleep -Milliseconds 500
Write-Host "[bench] log: $log"
python (Join-Path $repo "tools\bench_fps.py") $log --after-mark ingame
