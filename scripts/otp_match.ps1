# Unattended two-copy Online Team Play match on this PC: starts the local servers and
# two game copies (scripts\online_test.ps1 -Otp), drives both through
# Community > Lobby > Team Play Lobby with the scripted pads (src/dev_pad.cpp), P1
# creates a session, P2 joins it, they pick opposite sides, ready up, and play for
# -Seconds. Then everything is stopped and the logs, probe digests
# (probe_digest_<pid>.csv, NHL_PROBE=1) and screenshots are copied to -Out.
#
# Usage (from the repo root):
#   powershell -ExecutionPolicy Bypass -File scripts\otp_match.ps1 -Out <dir>
#   -Exe <path>        game program, relative to the repo (default: the optimized build)
#   -GameRoot <dir>    game files (default: the game\ junction beside -Exe)
#   -Seconds <n>       seconds of play after the intro (default 180)
#   -Env <k=v,...>     extra environment for both copies, e.g. NHL_PROBE=1,NHL_DET_SYNCJOBS=1
#   -Lock <file>       game window lock, created exclusively before launch and deleted at
#                      the end (default D:\rinkside-wt\game-run.lock; "" = none)
#   -Budget <s>        stop everything when the run (from taking the lock) reaches this
#                      many seconds (default 570)
#   -Versus            an Online Versus match on the dedicated relay instead (Versus Lobby
#                      room, Select Teams, Select Jerseys; online_test.ps1 -VersusRelay). Set
#                      NHL_VERSUS_REPEAT=1 in -Env for the patched 2-player comm.
#
# The menu walk is blind: fixed presses and waits, with a screenshot per step in
# <Out>\shots\p<N>_*.png to check where each copy was. A profile that has never run
# (out\online-local\p<N>\user empty) gets the first-run prompts first. Timings are
# for the optimized build on an i7-8700K; a slower PC may need longer waits.
param(
    [Parameter(Mandatory = $true)][string]$Out,
    [string]$Exe = "out\build\win-amd64-vk-opt\nhllegacy.exe",
    [string]$GameRoot = "",
    [int]$Seconds = 180,
    [string]$Env = "",
    [string]$Lock = "D:\rinkside-wt\game-run.lock",
    [int]$Budget = 570,
    [switch]$Versus
)
$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
$ol = Join-Path $repo "out\online-local"
if (-not $GameRoot) { $GameRoot = Join-Path (Split-Path (Join-Path $repo $Exe)) "game" }
$shots = Join-Path $Out "shots"
New-Item -ItemType Directory -Force $shots | Out-Null

function Say([string]$s) { Write-Host ("[otp-match {0,4}s] {1}" -f [int]$clock.Elapsed.TotalSeconds, $s) }
function Send([int]$n, [string[]]$lines) {
    $pad = Join-Path $ol "p$n\pad.txt"
    for ($try = 1; ; $try++) {   # the game empties the file while it runs, so it can be locked briefly
        try { Add-Content -Path $pad -Value ($lines -join "`r`n"); return }
        catch [System.IO.IOException] { if ($try -ge 20) { throw }; Start-Sleep -Milliseconds 100 }
    }
}
function Both([string[]]$lines) { Send 1 $lines; Send 2 $lines }
function Shot([string]$name) { Both @("shot $name") }
# Draw calls per frame from [nhl-vk-fps]: title ~63, menus ~90-180, on the ice 1000+.
function Draws([int]$n) {
    $m = Select-String -Path (Join-Path $ol "p$n\nhllegacy_p$n.log") -Pattern "draws/frame=(\d+)" -ErrorAction SilentlyContinue |
        Select-Object -Last 1
    if ($m) { [int]$m.Matches[0].Groups[1].Value } else { 0 }
}
function Check { if ($clock.Elapsed.TotalSeconds -ge $Budget) { throw "over the $Budget s budget" } }
function Pause([int]$s) { Check; Start-Sleep -Seconds $s }

if ($Lock) {
    while ($true) {
        try { New-Item -ItemType File $Lock -ErrorAction Stop | Out-Null; break }
        catch { Write-Host "[otp-match] waiting for $Lock"; Start-Sleep -Seconds 15 }
    }
}
$clock = [Diagnostics.Stopwatch]::StartNew()
$ok = $false
try {
    $fresh = -not (Get-ChildItem (Join-Path $ol "p1\user") -ErrorAction SilentlyContinue)
    foreach ($n in 1, 2) {
        # The game appends to its log: an old one would fool Draws and the "mark done" wait.
        Remove-Item (Join-Path $ol "p$n\*.png"), (Join-Path $ol "p$n\probe_*.*"),
            (Join-Path $ol "p$n\nhllegacy_p$n.log") -ErrorAction SilentlyContinue
    }
    foreach ($kv in ($Env -split "," | Where-Object { $_ })) {
        $k, $v = $kv -split "=", 2
        Set-Item -Path "Env:$k" -Value $v
    }
    & (Join-Path $PSScriptRoot "online_test.ps1") -Otp -VersusRelay:$Versus -Count 2 -Exe $Exe -GameRoot $GameRoot | Out-Null
    Say "started (fresh profiles: $fresh)"

    # Title: START is ignored until the game is ready.
    Pause 40
    Shot "p_01_title"
    foreach ($n in 1, 2) {
        for ($i = 0; $i -lt 20 -and (Draws $n) -lt 85; $i++) { Send $n @("START"); Pause 6 }
    }
    if ($fresh) {   # gamer type, gameplay style, controller settings, favorite team, tutorial
        Both @("wait 6000", "A", "wait 8000", "A", "wait 8000", "A", "wait 8000", "A", "wait 10000", "A")
        Pause 45
    }
    Pause 20    # "connecting to the RinkSide servers", then the welcome message
    Shot "p_02_welcome"
    Both @("A", "wait 5000")                     # Continue
    Pause 6
    Shot "p_03_main"
    Both @("DOWN", "wait 1500", "A", "wait 4000", "DOWN", "wait 1500", "A", "wait 6000")   # Community > Lobby
    Pause 14
    Shot "p_04_rooms"
    if ($Versus) { Both @("A", "wait 6000") }        # Versus Lobby (the first room)
    else { Both @("DOWN", "wait 1500", "A", "wait 6000") }   # Team Play Lobby
    Pause 9
    Shot "p_05_room"
    Send 1 @("X", "wait 5000", "A")                  # Create Session (defaults: Unranked)
    Pause 15
    Shot "p_05b_created"
    # P2: the room list is sorted by gamertag, so Player1 (in a game) is first.
    Send 2 @("A", "wait 3000", "A", "wait 3000", "A")   # Player1 > Join Game Session > OK
    Pause 14
    Shot "p_06_sides"
    Send 1 @("LEFT"); Send 2 @("RIGHT")
    Pause 3
    Both @("A")                                      # Set Ready
    Pause 15
    Shot "p_07_lineups"
    Both @("A")                                      # Advance (Versus: Select Jerseys)
    Pause 25
    # Position Lock: Set Ready (position: Any). The server moves both copies off the lineups
    # together, sometimes after the press, so press again (both at once: neither was ready)
    # while the ice has not come up.
    $streak = 0
    for ($try = 1; $try -le 3 -and $streak -lt 3; $try++) {
        Shot "p_08_poslock$try"
        Both @("A")
        $end = $clock.Elapsed.TotalSeconds + 30
        while ($clock.Elapsed.TotalSeconds -lt $end -and $streak -lt 3) {
            Pause 2
            if ((Draws 1) -ge 1000 -and (Draws 2) -ge 1000) { $streak++ } else { $streak = 0 }
        }
    }
    if ($streak -lt 3) { Shot "p_99_stuck"; Pause 2; throw "never reached the ice" }
    Pause 15
    Both @("A", "wait 2000", "A", "wait 2000", "A")   # skip the intro
    Pause 15
    Shot "p_09_play"
    Say "on the ice: playing $Seconds s"
    # Each copy skates its player around (different patterns, so the inputs differ).
    $moves = @{ 1 = @("LX 24000 1500", "LY 24000 1500", "A", "LX -24000 1500", "LY -24000 1500", "X")
                2 = @("LY -24000 1200", "LX -24000 1800", "X", "LY 24000 1200", "LX 24000 1800", "A") }
    foreach ($n in 1, 2) {
        $plan = @("mark ingame")
        $loops = [int]($Seconds / 8)
        for ($i = 0; $i -lt $loops; $i++) {
            $plan += $moves[$n] + @("wait 1760")   # 8 s a loop
            if ($i % 8 -eq 7) { $plan += "shot p$($n)_play_$i" }
        }
        Send $n ($plan + @("shot p_10_end", "mark done"))
    }
    $deadline = $clock.Elapsed.TotalSeconds + $Seconds + 30
    while ($clock.Elapsed.TotalSeconds -lt $deadline) {
        Pause 5
        $done = Select-String -Path (Join-Path $ol "p1\nhllegacy_p1.log") -Pattern "\[dev-pad\] mark done" -Quiet
        if ($done) { break }
    }
    $ok = $true
    Say "done"
} catch {
    Say "FAILED: $_"
} finally {
    & (Join-Path $PSScriptRoot "online_test.ps1") -Stop | Out-Null
    Start-Sleep -Seconds 2
    foreach ($n in 1, 2) {
        $d = Join-Path $ol "p$n"
        Copy-Item (Join-Path $d "nhllegacy_p$n.log") $Out -ErrorAction SilentlyContinue
        foreach ($csv in Get-ChildItem (Join-Path $d "probe_*.*") -ErrorAction SilentlyContinue) {
            Copy-Item $csv.FullName (Join-Path $Out "p$($n)_$($csv.Name)")
        }
        foreach ($png in Get-ChildItem (Join-Path $d "*.png") -ErrorAction SilentlyContinue) {
            $name = if ($png.Name -like "p_*") { "p$n" + $png.Name.Substring(1) } else { $png.Name }
            Move-Item $png.FullName (Join-Path $shots $name) -Force
        }
    }
    Copy-Item (Join-Path $repo "out\online-test\blaze\blaze.log") $Out -ErrorAction SilentlyContinue
    if ($Lock) { Remove-Item $Lock -ErrorAction SilentlyContinue }
    Say "stopped; results in $Out"
}
if (-not $ok) { exit 1 }
