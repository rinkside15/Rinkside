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
#   -Observer          also a third copy that watches (docs/netcode-research/observer-spec.md
#                      section 12): Blaze and the relay get a random observer key
#                      (NHL_DEDICATED_OBSERVER_KEY), the rig mints an observer for Player1's
#                      game (C1) and starts copy 3 at 127.0.0.4 (profile out\online-local\p3)
#                      with C4's env and -Env. It walks its own menus: no pad presses. Its
#                      probe digests are compared with the players' (digest_p*_p*.txt in -Out).
#                      Default -Budget 660.
#   -ObserverJoinAt <s> start the observer this many seconds into play (a mid-match join)
#                      instead of right after P2 joins the session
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
    [switch]$Versus,
    [switch]$Observer,
    [int]$ObserverJoinAt = -1
)
$ErrorActionPreference = "Stop"
if ($ObserverJoinAt -ge 0) { $Observer = $true }
if ($Observer -and -not $PSBoundParameters.ContainsKey("Budget")) { $Budget = 660 }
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

# The observer (-Observer): mint it for Player1's game, then start copy 3 with C4's env (and the
# -Env already in this session). Its relay is reached on loopback: the answer names the
# provider's public address, which this PC may not reach itself.
$obsKey = -join (1..32 | ForEach-Object { "{0:x}" -f (Get-Random -Maximum 16) })
$obsDelay = 0
function StartObserver {
    $answer = $null
    for ($try = 1; -not $answer; $try++) {
        try {
            $answer = Invoke-RestMethod "http://127.0.0.1:8082/nhl14/observers" -Method Post -TimeoutSec 10 `
                -Headers @{ "X-Observer-Key" = $obsKey } -ContentType "application/json" -Body '{"player":"Player1"}'
        } catch { if ($try -ge 3) { throw "observer mint failed: $_" }; Pause 3 }
    }
    $script:obsDelay = [int]$answer.delay
    Say "observer $($answer.name) minted: game $($answer.gameId), $($answer.mode), $($answer.delay) s behind"
    $dir = Join-Path $ol "p3"
    New-Item -ItemType Directory -Force (Join-Path $dir "user"), (Join-Path $dir "cache") | Out-Null
    $env:NHL_ONLINE_IP = "127.0.0.4"
    $env:NHL_PROFILE_NAME = $answer.name
    $env:NHL_ONLINE_TICKET = ""
    $env:NHL_ACCOUNT_TOKEN = ""
    $env:NHL_OBSERVER = "1"
    $env:NHL_OBSERVER_TOKEN = $answer.token
    $env:NHL_OBSERVER_STREAM = "127.0.0.1:" + ($answer.relay -split ":")[-1]
    $env:NHL_OBSERVER_MODE = $answer.mode
    Remove-Item Env:NHL_DEV_PAD -ErrorAction SilentlyContinue   # it walks its own menus
    Start-Process -FilePath (Join-Path $repo $Exe) -WorkingDirectory $dir -ArgumentList @(
        "--game_data_root", "`"$GameRoot`"",
        "--user_data_root", "`"$(Join-Path $dir 'user')`"",
        "--cache_root", "`"$(Join-Path $dir 'cache')`"",
        "--log_file", "`"$(Join-Path $dir 'nhllegacy_p3.log')`""
    ) | Out-Null
    foreach ($k in "NHL_OBSERVER", "NHL_OBSERVER_TOKEN", "NHL_OBSERVER_STREAM", "NHL_OBSERVER_MODE") { Remove-Item "Env:$k" }
    $script:obsStarted = $true
}
$obsStarted = $false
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
    foreach ($n in 1, 2, 3) {
        # The game appends to its log: an old one would fool Draws and the "mark done" wait.
        Remove-Item (Join-Path $ol "p$n\*.png"), (Join-Path $ol "p$n\probe_*.*"),
            (Join-Path $ol "p$n\nhllegacy_p$n.log") -ErrorAction SilentlyContinue
    }
    foreach ($kv in ($Env -split "," | Where-Object { $_ })) {
        $k, $v = $kv -split "=", 2
        Set-Item -Path "Env:$k" -Value $v
    }
    # Blaze (and the relays in its process) take observers with this key (Program.InitConfig).
    if ($Observer) { $env:NHL_DEDICATED_OBSERVER_KEY = $obsKey }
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
    if ($Observer -and $ObserverJoinAt -lt 0) { StartObserver }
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
    $playStart = $clock.Elapsed.TotalSeconds
    $deadline = $playStart + $Seconds + 30
    while ($clock.Elapsed.TotalSeconds -lt $deadline) {
        Pause 5
        if ($Observer -and -not $obsStarted -and $clock.Elapsed.TotalSeconds - $playStart -ge $ObserverJoinAt) { StartObserver }
        $done = Select-String -Path (Join-Path $ol "p1\nhllegacy_p1.log") -Pattern "\[dev-pad\] mark done" -Quiet
        if ($done) { break }
    }
    # The observer runs behind by the delay (and a late joiner by its fast-forward): let it catch up.
    if ($obsStarted) { Pause ([Math]::Min($obsDelay + 20, [Math]::Max(0, $Budget - 30 - [int]$clock.Elapsed.TotalSeconds))) }
    $ok = $true
    Say "done"
} catch {
    Say "FAILED: $_"
} finally {
    & (Join-Path $PSScriptRoot "online_test.ps1") -Stop | Out-Null
    Start-Sleep -Seconds 2
    foreach ($n in 1, 2, 3) {
        if ($n -eq 3 -and -not $obsStarted) { continue }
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
    # The observer's digests against the players' (observer-spec section 7), from p1/p2's kickoff.
    $digests = 1..3 | ForEach-Object { Get-ChildItem $Out -Filter "p$($_)_probe_digest_*.csv" -ErrorAction SilentlyContinue | Select-Object -First 1 }
    if ($obsStarted -and @($digests | Where-Object { $_ }).Count -eq 3) {
        $compare = Join-Path $repo "tools\digest_compare.py"
        py $compare $digests[0].FullName $digests[1].FullName | Set-Content (Join-Path $Out "digest_p1_p2.txt")
        $kick = Select-String -Path (Join-Path $Out "digest_p1_p2.txt") -Pattern "kickoff: (\d+)" | Select-Object -First 1
        $kickArgs = if ($kick) { @("--kickoff", $kick.Matches[0].Groups[1].Value) } else { @() }
        foreach ($pair in @(@(0, 2, "p1_p3"), @(1, 2, "p2_p3"))) {
            py $compare $digests[$pair[0]].FullName $digests[$pair[1]].FullName @kickArgs | Set-Content (Join-Path $Out "digest_$($pair[2]).txt")
        }
        foreach ($f in "p1_p2", "p1_p3", "p2_p3") {
            $first = Select-String -Path (Join-Path $Out "digest_$f.txt") -Pattern "first differing tick|identical on every" | Select-Object -First 1
            Say "digests $f`: $(if ($first) { $first.Line } else { 'no common ticks' })"
        }
    } elseif ($obsStarted) { Say "digests: not all three copies wrote one (run with -Env NHL_PROBE=1)" }
    if ($Lock) { Remove-Item $Lock -ErrorAction SilentlyContinue }
    Say "stopped; results in $Out"
}
if (-not $ok) { exit 1 }
