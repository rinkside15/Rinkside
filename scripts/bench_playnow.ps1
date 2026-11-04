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
#   -Shots <n>        n extra screenshots spread over the measured play
#                     (play_01.png ...), for checking rendering changes
#   -ExtraArgs <s>    extra game command-line flags, e.g. SDK cvars
#                     ("--vulkan_allow_present_mode_immediate=false")
#   -Profile <dir>    user-data dir to copy in as the profile (default:
#                     out\bench\profile-template if present). A profile that has
#                     played Play Now once boots straight into that matchup on
#                     START, skipping every menu. Without one the script walks
#                     the first-run menus, which occasionally drop a press.
#
# Every run starts from a copy of the profile (or a new, empty user-data dir),
# so the menu path is the same each time. Shots of the key screens land in the
# run folder for checking that the script really reached gameplay.
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [string]$Exe = "out\build\win-amd64-vk-opt\nhllegacy.exe",
    [int]$Seconds = 180,
    [int]$FpsCap = -1,
    [string]$Tag = "",
    [string]$Env = "",
    [string]$Cache = "",
    [string]$Profile = "",
    [string]$ExtraArgs = "",
    [int]$Shots = 0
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
if (-not $Profile) {
    $tpl = Join-Path $repo "out\bench\profile-template"
    if (Test-Path $tpl) { $Profile = $tpl }
}
if ($Profile) {
    Remove-Item -Recurse -Force (Join-Path $run "user")
    Copy-Item -Recurse $Profile (Join-Path $run "user")
}
$pad = Join-Path $run "pad.txt"
$log = Join-Path $run "bench.log"

# The scripted pad (src/dev_pad.cpp) runs the command file in order, so this
# script feeds it a step at a time and checks the game's state between steps:
# [nhl-vk-fps] reports draws/frame, ~60-100 in menus and 1000+ on the ice.
Set-Content -Path $pad -Value ""
# The game reads the file while it runs, so a write can briefly find it locked.
function Send([string[]]$lines) {
    for ($try = 1; ; $try++) {
        try { Add-Content -Path $pad -Value ($lines -join "`r`n"); return }
        catch [System.IO.IOException] { if ($try -ge 20) { throw } ; Start-Sleep -Milliseconds 100 }
    }
}
function LastDraws {
    if (-not (Test-Path $log)) { return 0 }
    $m = Select-String -Path $log -Pattern "draws/frame=(\d+)" | Select-Object -Last 1
    if ($m) { return [int]$m.Matches[0].Groups[1].Value } else { return 0 }
}
# True once three consecutive samples (~6 s) show on-ice draw counts.
function WaitGameplay([int]$timeoutSec) {
    $end = (Get-Date).AddSeconds($timeoutSec)
    $streak = 0
    while ((Get-Date) -lt $end -and -not $p.HasExited) {
        Start-Sleep -Seconds 2
        if ((LastDraws) -ge 1000) { if (++$streak -ge 3) { return $true } } else { $streak = 0 }
    }
    return $false
}
# From the main menu into a CPU-vs-CPU Play Now game (pad left in the middle).
$fromMainMenu = @(
    "shot 02_main_menu", "A",   # Play
    "wait 5000", "A",           # Play Now
    "wait 8000", "shot 03_teams", "A",       # teams
    "wait 10000", "A",          # jerseys
    "wait 20000", "A",          # Advance to Gameplay
    "wait 30000", "START",      # starting lineups
    "wait 15000", "A", "wait 2000", "A"      # skip the intro
)
# First-run prompts of a brand-new profile, ending on the main menu.
$firstRun = @(
    "wait 8000", "A",           # gamer type
    "wait 8000", "A",           # gameplay style
    "wait 8000", "A",           # controller settings
    "wait 8000", "A",           # favorite team
    "wait 10000", "A",          # tutorial: No
    "wait 8000"
)

Get-Process nhllegacy -ErrorAction SilentlyContinue | Stop-Process -Force
$env:NHL_VK_BACKEND = "1"
$env:NHL_FPS_CAP = "$FpsCap"
$env:NHL_DEV_PAD = $pad
foreach ($kv in ($Env -split "," | Where-Object { $_ })) {
    $k, $v = $kv -split "=", 2
    Set-Item -Path "Env:$k" -Value $v
}
$gameArgs = @(
    "--game_data_root", "`"$GameRoot`"",
    "--user_data_root", "`"$(Join-Path $run 'user')`"",
    "--cache_root", "`"$cacheDir`"",
    "--log_file", "`"$log`""
)
$gameArgs += @($ExtraArgs -split " " | Where-Object { $_ })
$p = Start-Process -FilePath $exePath -WorkingDirectory $run -PassThru -ArgumentList $gameArgs
Write-Host "[bench] running $Tag (pid $($p.Id))"
# Boot time varies and the title ignores START until it is ready, so press it
# every 6 s until the game is past the title: the title draws ~60 per frame,
# the main menu ~90+ and gameplay 1000+.
Start-Sleep -Seconds 40
Send @("shot 01_title")
for ($i = 0; $i -lt 25 -and -not $p.HasExited; $i++) {
    Send @("START")
    Start-Sleep -Seconds 6
    if ((LastDraws) -ge 85) { break }
}
if ($Profile) {
    # A saved profile sometimes resumes its last matchup straight from the
    # title screen; otherwise START lands on the main menu.
    if (-not (WaitGameplay 6)) {
        Write-Host "[bench] main menu: walking Play > Play Now"
        Send $fromMainMenu
    }
} else {
    Send ($firstRun + $fromMainMenu)
}
if (-not (WaitGameplay 240)) {
    Send @("shot 99_stuck")
    Start-Sleep -Seconds 2
    if (-not $p.HasExited) { $p.Kill() }
    Write-Host "[bench] FAILED: never reached gameplay (see 99_stuck.png in $run)"
    exit 1
}
Start-Sleep -Seconds 15   # past the opening faceoff animation
# Unfocused windows get throttled presents (and uneven frames), so put the game
# in front before measuring. Windows only lets a background process take the
# foreground right after a key event, hence the Alt tap.
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class BenchFg {
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
}
'@
$p.Refresh()
if ($p.MainWindowHandle -ne [IntPtr]::Zero) {
    [BenchFg]::keybd_event(0x12, 0, 0, [UIntPtr]::Zero)   # Alt down
    [BenchFg]::keybd_event(0x12, 0, 2, [UIntPtr]::Zero)   # Alt up
    [BenchFg]::ShowWindow($p.MainWindowHandle, 9) | Out-Null   # SW_RESTORE
    [BenchFg]::SetForegroundWindow($p.MainWindowHandle) | Out-Null
}
Start-Sleep -Seconds 1
$measure = @("shot 04_gameplay", "mark ingame")
if ($Shots -gt 0) {
    $step = [int]($Seconds * 1000 / ($Shots + 1))
    for ($s = 1; $s -le $Shots; $s++) { $measure += @("wait $step", ("shot play_{0:D2}" -f $s)) }
    $measure += "wait $($Seconds * 1000 - $step * $Shots)"
} else {
    $measure += "wait $($Seconds * 1000)"
}
Send ($measure + @("shot 05_end", "mark done"))
Write-Host "[bench] in gameplay; measuring $Seconds s"
# Game CPU over the measured play: what one server copy of a match would cost.
$p.Refresh(); $cpu0 = $p.TotalProcessorTime; $wall = [Diagnostics.Stopwatch]::StartNew()
$deadline = (Get-Date).AddSeconds($Seconds + 60)
while (-not $p.HasExited -and (Get-Date) -lt $deadline) {
    Start-Sleep -Seconds 5
    if (Select-String -Path $log -Pattern "\[dev-pad\] mark done" -Quiet) { break }
}
if (-not $p.HasExited) {
    $p.Refresh(); $cpuS = ($p.TotalProcessorTime - $cpu0).TotalSeconds; $wallS = $wall.Elapsed.TotalSeconds
    Write-Host ("game CPU: {0:N1} s over {1:N1} s wall = {2:N2} cores" -f $cpuS, $wallS, ($cpuS / $wallS))
    $p.Kill()
}
Start-Sleep -Milliseconds 500
Write-Host "[bench] log: $log"
python (Join-Path $repo "tools\bench_fps.py") $log --after-mark ingame
if ($env:NHL_PROBE -eq "1") { python (Join-Path $repo "tools\probe_ticks.py") $log }
# Seconds in the measured window when the game window was in the background.
# The fps above counts frames the game rendered; this is what reached the
# screen (the in-game counter), which is lower when frames are dropped.
$afterMark = $false; $bg = 0; $fg = 0; $shown = @()
foreach ($line in Get-Content $log) {
    if ($line -match "\[dev-pad\] mark ingame") { $afterMark = $true }
    if ($afterMark -and $line -match "\[nhl-present\] fps=([\d.]+).* focus=(\d)") {
        if ($Matches[2] -eq "1") { $fg++; $shown += [double]$Matches[1] } else { $bg++ }
    }
}
if ($shown.Count) {
    $sorted = $shown | Sort-Object
    $avg = ($shown | Measure-Object -Average).Average
    Write-Host ("shown on screen: fps avg {0:N1}  median {1:N1}  5% low {2:N1}" -f $avg,
        $sorted[[int]($sorted.Count / 2)], $sorted[[int]($sorted.Count * 0.05)])
}
Write-Host "window focused: $fg s, in background: $bg s$(if ($bg -gt 0) { '  (WARNING: background seconds are throttled)' })"
