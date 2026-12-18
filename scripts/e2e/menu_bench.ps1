# Menu benchmark: boots a build with the menu probe on (NHL_MENU_PROBE, shared/diagnostics/menu_probe.cpp),
# gets to the main menu as launch_time.ps1 does, walks a fixed menu route with the scripted
# pad (NHL_DEV_PAD, shared/diagnostics/dev_pad.cpp) and summarizes it with tools/analysis/menu_bench.py.
#
#   powershell -File scripts\e2e\menu_bench.ps1 -GameRoot "D:\NHL Legacy\game" -Dir <runs dir>
#     -Exe <path>       build to measure (default: the optimized build)
#     -FpsCap <n|-1>    NHL_FPS_CAP (default 144; -1 = uncapped)
#     -Display <0|1|2>  windowed, borderless or exclusive fullscreen (written to the
#                       build's nhl_enhancements.ini before the run; default 0)
#     -Runs <n>         runs in a row (default 3)
#     -Tag <name>       run name prefix (default: cap<FpsCap>)
#     -Profile <dir>    user-data dir copied in for every run (default <Dir>\profile-template;
#                       without one the run walks a new profile's first-run screens and
#                       saves the result there)
#     -Commands <file>  instead of the route: send these dev-pad lines once at the menu
#                       (exploring the menus; shots land in the run folder)
#     -Env <k=v,...>    extra environment variables
#     -ExtraArgs "<a> <b>" extra game command-line arguments (SDK cvars, e.g. --direct_host_resolve=false)
#     -Light 0          real settings (default 1: a 640x360 window, 1x internal resolution, no 1080p
#                       scale, no AA/anisotropic/shadow softening, below normal priority: tests stay
#                       light on the PC; -Display is then ignored)
#
# Each run gets <Dir>\<tag>-<n>\ (log, probe file, pad file, shots); the pipeline cache
# <Dir>\cache is shared, so every run after the first is warm.
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [Parameter(Mandatory = $true)][string]$Dir,
    [string]$Exe = "out\build\win-amd64-vk-opt\nhllegacy.exe",
    [int]$FpsCap = 144,
    [int]$Display = 0,
    [int]$Runs = 3,
    [string]$Tag = "",
    [string]$Profile = "",
    [string]$Commands = "",
    [string]$Env = "",
    [string]$ExtraArgs = "",
    [int]$Light = 1,
    [int]$TimeoutSec = 700
)
if (-not $env:NHL_MUTE) { $env:NHL_MUTE = "1" }   # test copies stay silent (NHL_MUTE=0 to hear them)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$exePath = if ([IO.Path]::IsPathRooted($Exe)) { $Exe } else { Join-Path $repo $Exe }
if (-not (Test-Path $exePath)) { throw "build not found: $exePath" }
$Dir = [IO.Path]::GetFullPath($Dir)
if (-not $Tag) { $Tag = if ($FpsCap -lt 0) { "uncapped" } else { "cap$FpsCap" } }
if (-not $Profile) { $Profile = Join-Path $Dir "profile-template" }
$cache = Join-Path $Dir "cache"
New-Item -ItemType Directory -Force $cache | Out-Null

# The route. "mark step <kind> <name>" tells tools/analysis/menu_bench.py what to measure: nav = the
# press moves a highlight, open/back = a screen change, idle = no press (pacing at rest).
# Unmarked presses only move into position. Each block runs $Reps times. The main menu of
# a profile past its first-run screens is a list: PLAY, LEADERBOARDS, CUSTOMIZE, then the
# featured ONLINE VERSUS PLAY ... Offline, Online Versus loads its landing screen with a
# "must be signed in" box whose OK (A) goes back to the main menu.
$Reps = 3
$route = @("mark step idle main_menu", "wait 5000")
function Nav([string]$name, [string[]]$buttons, [int]$ms = 1200) {
    foreach ($b in $buttons) { $script:route += @("mark step nav $name", $b, "wait $ms") }
}
function Plain([string[]]$buttons) { foreach ($b in $buttons) { $script:route += @($b, "wait 900") } }
for ($r = 0; $r -lt $Reps; $r++) { Nav "main_menu" @("DOWN", "DOWN", "UP", "UP") }
for ($r = 0; $r -lt $Reps; $r++) {
    $route += @("mark step open play", "A", "wait 5000", "mark step back play", "B", "wait 5000")
}
for ($r = 0; $r -lt $Reps; $r++) {
    $route += @("A", "wait 4000", "mark step open play_now", "A", "wait 8000")
    Nav "team_list" @("DOWN", "DOWN", "DOWN", "UP", "UP", "UP") 1500
    $route += @("mark step back play_now", "B", "wait 6000", "B", "wait 4000")
}
for ($r = 0; $r -lt $Reps; $r++) {
    Plain @("DOWN", "DOWN")
    $route += @("mark step open customize", "A", "wait 5000")
    Nav "customize_list" @("DOWN", "DOWN", "DOWN", "DOWN", "DOWN", "DOWN", "DOWN", "DOWN") 700
    $route += @("mark step open settings", "A", "wait 6000", "shot settings_$r",
        "mark step back settings", "B", "wait 5000")
    Plain @("UP", "UP", "UP", "UP", "UP", "UP", "UP", "UP")
    $route += @("mark step back customize", "B", "wait 5000")
    Plain @("UP", "UP")
}
for ($r = 0; $r -lt $Reps; $r++) {
    Plain @("DOWN", "DOWN", "DOWN")
    $route += @("mark step open online", "A", "wait 10000", "shot online_$r",
        "mark step back online", "A", "wait 6000")
    Plain @("UP", "UP", "UP")
}
$route += @("mark step idle end", "wait 5000", "shot end", "mark done")

function Send([string]$pad, [string[]]$lines) {
    $bytes = [Text.Encoding]::ASCII.GetBytes(($lines -join "`r`n") + "`r`n")
    for ($try = 1; ; $try++) {
        try {
            $file = [IO.File]::Open($pad, 'Append', 'Write', 'ReadWrite, Delete')
            try { $file.Write($bytes, 0, $bytes.Length) } finally { $file.Dispose() }
            return
        }
        catch [System.IO.IOException] { if ($try -ge 20) { throw }; Start-Sleep -Milliseconds 50 }
    }
}

function RunOnce([string]$name) {
    $run = Join-Path $Dir $name
    if (Test-Path $run) { Remove-Item -Recurse -Force $run }
    New-Item -ItemType Directory -Force $run | Out-Null
    $user = Join-Path $run "user"
    $newProfile = -not (Test-Path $Profile)
    if ($newProfile) { New-Item -ItemType Directory -Force $user | Out-Null }
    else { Copy-Item -Recurse $Profile $user }
    $log = Join-Path $run "game.log"
    $pad = Join-Path $run "pad.txt"
    Set-Content -Path $pad -Value ""
    $ini = Join-Path (Split-Path $exePath) "nhl_enhancements.ini"
    if ($Light) {
        Set-Content -Path $ini -Value (@("display_mode=0", "fullscreen=0", "window_width=640", "window_height=360",
            "render_1080p=0", "supersampling=1", "anisotropic=0", "fxaa=0", "shadow_filter_linear=0",
            "ffx_effect=bilinear", "fps_cap=$FpsCap") -join "`n")
        $env:NHL_VK_FULLSCREEN = "0"
        $env:NHL_VK_WINDOW = "640x360"
        $env:NHL_VK_SS = "1"
        $env:NHL_VK_SHADOW_FILTER = "0"
        $env:NHL_VK_SHADOW_BLUR = "0"
    } else {
        Set-Content -Path $ini -Value "display_mode=$Display`nfullscreen=$([int]($Display -ne 0))`nfps_cap=$FpsCap"
    }
    $env:NHL_VK_BACKEND = "1"
    $env:NHL_DEV_PAD = $pad
    $env:NHL_LOG_ASSET_OPENS = "1"
    $env:NHL_MENU_PROBE = Join-Path $run "probe.txt"
    $env:NHL_FPS_CAP = "$FpsCap"
    foreach ($kv in ($Env -split "," | Where-Object { $_ })) {
        $k, $v = $kv -split "=", 2
        Set-Item -Path "Env:$k" -Value $v
    }
    $gameArgs = @("--game_data_root", "`"$GameRoot`"", "--user_data_root", "`"$user`"",
        "--cache_root", "`"$cache`"", "--log_file", "`"$log`"")
    if ($ExtraArgs) { $gameArgs += ($ExtraArgs -split " " | Where-Object { $_ }) }
    $p = Start-Process -FilePath $exePath -WorkingDirectory $run -PassThru -ArgumentList $gameArgs
    if ($Light) { try { $p.PriorityClass = "BelowNormal" } catch {} }
    Write-Host "[menu-bench] $name (pid $($p.Id))"
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    $ok = $false
    try {
        # Boot: A at the language picker, START from the legal screen on. Pressing stops when
        # the main menu background starts loading (a START that reached the menu itself
        # would open Play Now), or for a new profile when a screen draws 85+ per frame.
        $seen = 0; $button = "A"; $menu = $false; $pressing = $true
        while (-not $p.HasExited -and (Get-Date) -lt $deadline -and -not $menu) {
            if ($pressing) { Send $pad @("$button 100") }
            Start-Sleep -Milliseconds 300
            if (-not (Test-Path $log)) { continue }
            $f = [IO.File]::Open($log, 'Open', 'Read', 'ReadWrite')
            try { $f.Position = $seen; $new = (New-Object IO.StreamReader($f)).ReadToEnd(); $seen = $f.Length }
            finally { $f.Close() }
            if ($new.Contains("[db-open] db\nhlng.db")) { $button = "START" }
            if ($new.Contains("nhlmainmenubackground.big")) { $pressing = $false }
            if ($new -match "draws/frame=(8[5-9]|9\d|\d{3,})") { $menu = $true }
        }
        if (-not $menu) { Write-Host "[menu-bench] FAILED: no menu within $TimeoutSec s"; return $false }
        Start-Sleep -Seconds 6   # the menu's own intro animation
        if ($newProfile -and -not $Commands) {
            # A new profile's first-run screens (as bench_playnow.ps1), then save it.
            Send $pad @("shot first_run_0", "A", "wait 8000", "shot first_run_1", "A", "wait 8000",
                "shot first_run_2", "A", "wait 8000", "shot first_run_3", "A", "wait 8000",
                "shot first_run_4", "A", "wait 10000", "shot first_run_5", "A", "wait 10000",
                "shot main_menu", "mark done")
        } elseif ($Commands) {
            Send $pad ((Get-Content $Commands) + @("mark done"))
        } else {
            # Put the window in front: a background window gets throttled presents.
            $p.Refresh()
            if ($p.MainWindowHandle -ne [IntPtr]::Zero) {
                [MenuBenchFg]::keybd_event(0x12, 0, 0, [UIntPtr]::Zero)
                [MenuBenchFg]::keybd_event(0x12, 0, 2, [UIntPtr]::Zero)
                [MenuBenchFg]::SetForegroundWindow($p.MainWindowHandle) | Out-Null
            }
            Send $pad (@("shot main_menu") + $route)
        }
        while (-not $p.HasExited -and (Get-Date) -lt $deadline) {
            Start-Sleep -Milliseconds 500
            if (Select-String -Path $log -Pattern "\[dev-pad\] mark done" -Quiet) { $ok = $true; break }
        }
        if (-not $ok) { Write-Host "[menu-bench] FAILED: route not done within $TimeoutSec s" }
    } finally {
        if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit(10000) | Out-Null }
    }
    if ($ok -and $newProfile -and -not $Commands) {
        Copy-Item -Recurse $user $Profile
        Write-Host "[menu-bench] saved the profile to $Profile; check $run\main_menu.png"
    }
    return $ok
}

Add-Type @'
using System; using System.Runtime.InteropServices;
public static class MenuBenchFg {
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
}
'@
$done = @()
for ($i = 1; $i -le $Runs; $i++) {
    $creating = -not (Test-Path $Profile) -and -not $Commands
    $name = if ($creating) { "profile-run" } else { "$Tag-$i" }
    $ok = RunOnce $name
    if (-not (Test-Path $Profile)) { break }
    if ($ok -and -not $creating) { $done += Join-Path $Dir $name }
}
if ($done.Count -and -not $Commands) { python (Join-Path $repo "tools\analysis\menu_bench.py") @done }
