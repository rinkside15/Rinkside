# Three humans in one Team Play lobby session, a 2 v 1 lineup, and the match must load and play.
# Starts the local servers and three copies (scripts\online_test.ps1 -Otp -Count 3) and drives them
# with the scripted pads (src/dev_pad.cpp): main menu > Lobby > Team Play Lobby, Player1 creates a
# session (OTP Club Rules on, the default), Players 2 and 3 join. At side select Player1's cursor
# waits on RW while Player2 readies at LW, then walks down past him to LD (no player may show in two
# rows: the side select's own row trace, NHL_APT_TRACE) and readies there, Player3 readies alone on
# the other side, both
# captains ready their teams. Then every copy must stay up, Blaze must log "All players are done
# loading" and play must start. 0.25.0 crashed a copy here every time (call to 0 / heap faults).
#
#   powershell -ExecutionPolicy Bypass -File scripts\three_humans.ps1 -Out <dir> -GameRoot <game>
#   -Exe <path>      game program, relative to the repo (default: the optimized build)
#   -GameRoot <dir>  game files; its _mods must come from this checkout's tools\ui_patch.py
#   -Format 5|3      5 on 5 (default) or 3 on 3 (NHL_TEST_SKATERS=3: the session Player1 makes)
#   -Lock <file>     game window lock (default D:\rinkside-wt\game-run.lock; "" = none)
#   -PlaySeconds <n> seconds of play after the puck drops (default 45); every copy runs NHL_PROBE=1 and
#                    Players 2 and 3 must match Player1 tick for tick from kickoff (digest_p1_p*.txt)
#   -Light 0         full speed (default 1: NHL_TEST_LIGHT, 640x360 windows, lowest resolution, below normal priority)
# Each copy's first-faceoff lineup must put everyone at the position they readied at
# (src/online/lobby_positions.cpp; players reported picking C and playing goalie).
# <Out>\summary.txt ends with PASS/FAIL per check; screenshots and logs land in <Out>.
param(
    [Parameter(Mandatory = $true)][string]$Out,
    [string]$Exe = "out\build\win-amd64-vk-opt\nhllegacy.exe",
    [string]$GameRoot = "",
    [ValidateSet("5", "3")][string]$Format = "5",
    [string]$Lock = "D:\rinkside-wt\game-run.lock",
    [int]$Budget = 420,
    [int]$Light = 1,
    [int]$PlaySeconds = 45
)
$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
$ol = Join-Path $repo "out\online-local"
$blazeLog = Join-Path $repo "out\online-test\blaze\blaze.log"
if (-not $GameRoot) { $GameRoot = Join-Path (Split-Path (Join-Path $repo $Exe)) "game" }
New-Item -ItemType Directory -Force $Out | Out-Null
. (Join-Path $PSScriptRoot "logscan.ps1")
$summary = Join-Path $Out "summary.txt"
$clock = [Diagnostics.Stopwatch]::StartNew()
function Say([string]$s) {
    $line = "[three-humans {0,4}s] {1}" -f [int]$clock.Elapsed.TotalSeconds, $s
    Write-Host $line; Add-Content -Path $summary -Value $line
}
$verdicts = @()
function Verdict([string]$what, $pass, [string]$detail = "") {
    $script:verdicts += "{0} {1}{2}" -f $(if ([bool]$pass) { "PASS" } else { "FAIL" }), $what, $(if ($detail) { ": $detail" } else { "" })
}
function LogOf([int]$n) { Join-Path $ol "p$n\nhllegacy_p$n.log" }
function LogSize([int]$n) { try { (Get-Item (LogOf $n) -ErrorAction Stop).Length } catch { 0 } }
function LogFrom([int]$n, [long]$from) {
    try {
        $fs = [IO.File]::Open((LogOf $n), "Open", "Read", "ReadWrite, Delete")
        try { $null = $fs.Seek($from, "Begin"); (New-Object IO.StreamReader $fs).ReadToEnd() } finally { $fs.Dispose() }
    } catch { "" }
}
# The game empties the pad file as it reads it: append with sharing, retry while it is busy.
function Send([int]$n, [string[]]$lines) {
    $bytes = [Text.Encoding]::ASCII.GetBytes(($lines -join "`r`n") + "`r`n")
    for ($try = 1; ; $try++) {
        try {
            $fs = [IO.File]::Open((Join-Path $ol "p$n\pad.txt"), "Append", "Write", "ReadWrite, Delete")
            try { $fs.Write($bytes, 0, $bytes.Length) } finally { $fs.Dispose() }
            return
        } catch { if ($try -ge 20) { throw }; Start-Sleep -Milliseconds 100 }
    }
}
function Pause([double]$s) {
    if ($clock.Elapsed.TotalSeconds -ge $Budget) { throw "over the $Budget s budget" }
    Start-Sleep -Milliseconds ([int]($s * 1000))
}
function Blaze([string]$pattern) { [bool](LogMatch $blazeLog $pattern) }
function Draws([int]$n) { $m = LogMatch (LogOf $n) "draws/frame=(\d+)" -Last; if ($m) { [int]$m.Groups[1].Value } else { 0 } }
function Until([string]$what, [int]$max, [scriptblock]$cond) {
    $end = $clock.Elapsed.TotalSeconds + $max
    while (-not (& $cond)) {
        if ($clock.Elapsed.TotalSeconds -ge $end) { Shots "99_stuck"; throw "no $what after $max s" }
        Pause 0.5
    }
    Say $what
}
function Go([string]$what, [int[]]$who, [string[]]$press, [string]$until, [int]$max = 30) {
    $from = @{}
    foreach ($n in $who) { $from[$n] = LogSize $n; Send $n $press }
    Until $what $max { @($who | Where-Object { (LogFrom $_ $from[$_]) -notmatch $until }).Count -eq 0 }
}
# Presses $button until the copy's log shows $handled (an early press can be dropped).
function Press([int[]]$who, [string]$button, [string]$handled) {
    foreach ($n in $who) {
        for ($try = 1; ; $try++) {
            $from = LogSize $n
            Send $n @($button)
            $end = $clock.Elapsed.TotalSeconds + 0.8
            while ($clock.Elapsed.TotalSeconds -lt $end -and (LogFrom $n $from) -notmatch $handled) { Start-Sleep -Milliseconds 100 }
            if ((LogFrom $n $from) -match $handled) { break }
            if ($try -ge 10) { throw "Player$n never took $button" }
        }
    }
}
function Shots([string]$name) { foreach ($n in 1..3) { Send $n @("shot p_$name") } }
function Down { @(1..3 | Where-Object { (LogMatch (LogOf $_) "\[FATAL\]") -or -not (Get-Process -Id $pids[$_] -ErrorAction SilentlyContinue) }) }

if ($Lock) {
    while ($true) {
        try { New-Item -ItemType File $Lock -ErrorAction Stop | Out-Null; break }
        catch { Write-Host "[three-humans] waiting for $Lock"; Start-Sleep -Seconds 15 }
    }
}
Set-Content -Path $summary -Value ("three_humans.ps1 -Format {0} at {1:yyyy-MM-dd HH:mm:ss}, exe {2}, game {3}" -f $Format, (Get-Date), $Exe, $GameRoot)
$ok = $false
$pids = @{}
try {
    foreach ($n in 1..3) { Remove-Item (Join-Path $ol "p$n\*.png"), (Join-Path $ol "p$n\probe_digest_*.csv"), (LogOf $n) -ErrorAction SilentlyContinue }
    $env:NHL_FPS_CAP = "60"
    $env:NHL_APT_TRACE = "1"   # the menu gates and the side select's row trace
    $env:NHL_FAST_BOOT = "4"
    $env:NHL_LOG_ASSET_OPENS = "1"   # the screens the steps wait for
    $env:NHL_TEST_LIGHT = "$Light"   # lighter copies (scripts\online_local.ps1)
    $env:NHL_PROBE = "1"             # per-tick digests: the copies must stay identical
    if ($Format -eq "3") { $env:NHL_TEST_SKATERS = "3" }   # only Player1 makes a session
    & (Join-Path $PSScriptRoot "online_test.ps1") -Otp -Count 3 -Exe $Exe -GameRoot $GameRoot | Out-Null
    foreach ($p in Get-CimInstance Win32_Process -Filter "Name='nhllegacy.exe'") {
        foreach ($n in 1..3) { if ($p.CommandLine -like "*online-local\p$n\user*") { $pids[$n] = $p.ProcessId } }
    }
    Say "started"
    # A at the language picker until the legal screen, then START at the title (its draw count).
    $last = @{ 1 = -9; 2 = -9; 3 = -9 }
    Until "past the title" 150 {
        foreach ($n in 1..3) {
            if (-not (LogMatch (LogOf $n) "\[db-open\] db\\nhlng\.db")) { Send $n @("A 100"); continue }
            $d = Draws $n
            if ($d -ge 55 -and $d -lt 85 -and $clock.Elapsed.TotalSeconds - $last[$n] -ge 3) { Send $n @("START"); $last[$n] = $clock.Elapsed.TotalSeconds }
        }
        @(1..3 | Where-Object { (Draws $_) -lt 85 }).Count -eq 0
    }
    Until "all signed in" 120 { @(1..3 | Where-Object { -not (Blaze "Player$($_): logged in") }).Count -eq 0 }
    Until "all at the welcome" 30 { @(1..3 | Where-Object { (LogFrom $_ 0) -notmatch "\[asset-open\] \S*\\welcomebackscreen\.big[\s\S]*onAnimateInComplete" }).Count -eq 0 }
    Go "all in the main menu" 1, 2, 3 @("A") "Flow menu change: true"
    # Main menu: Play, Leaderboards, Lobby (2 down) > the room list > Team Play Lobby (the first room).
    Press 1, 2, 3 "DOWN" "mainMenuItems::handleEvent"
    Pause 1   # a second DOWN sent at once was dropped now and then (the copy opened Leaderboards)
    Press 1, 2, 3 "DOWN" "mainMenuItems::handleEvent"
    Go "the room list" 1, 2, 3 @("wait 500", "A") "\[asset-open\] \S*\\roomlistscreen\.big[\s\S]*onAnimateInComplete"
    Go "in the room" 1, 2, 3 @("wait 1500", "A") "\[asset-open\] \S*\\lobby\\room\.big[\s\S]*onAnimateInComplete"
    $from = @{ 1 = (LogSize 1); 2 = (LogSize 2); 3 = (LogSize 3) }
    Go "Player1's create session screen" 1 @("X") "\[asset-open\] \S*\\createsessionscreen\.big[\s\S]*onAnimateInComplete"
    Send 1 @("shot p_01_create", "wait 300", "A")
    Until "session created" 30 { Blaze "Player1: (createGame|resetDedicatedServer)" }
    foreach ($n in 2, 3) {   # the room's list: Player1 (in a game) first > Join Game Session > OK
        Go "Player$n's game menu" $n @("wait 2000", "A") "\[asset-open\] \S*\\actionpopup\.big"
        Go "Player$n's join prompt" $n @("A") "Flow popup change: true"
        Send $n @("A")
        Until "Player$n joined" 30 { Blaze "Player$($n): connection to Player$($n) CONNECTED" }
    }
    Until "all at side select" 40 { @(1..3 | Where-Object { (LogFrom $_ $from[$_]) -notmatch "\[asset-open\] \S*\\nhlsideselectscreen\.big[\s\S]*onAnimateInComplete" }).Count -eq 0 }
    if ($Format -eq "3") { Verdict "the session is 3 on 3" ((LogFrom 1 0) -match "\[3v3\] session: 3 skaters") }
    # Player1's cursor goes to RW; then Player2 readies at LW (C, down twice) and captains the left
    # side; then Player1 walks down past him to LD. After each step Player1's side must show it once
    # (0.25.0 left it on RW too: the same player in two rows).
    $p1 = LogSize 1
    Send 1 @("LEFT", "wait 1500")
    Pause 2
    $rows = @(); $twice = @()
    function Step([int]$i) {
        $at = LogSize 1
        Send 1 @("DOWN")
        Pause 1.5
        $text = LogFrom 1 $at
        $sel = [regex]::Matches($text, "m_highlightedrow = (\d+)")
        $row = if ($sel.Count) { [int]$sel[$sel.Count - 1].Groups[1].Value } else { -1 }
        $script:rows += $row
        # The first six rows the step redraws are its side's, C to G.
        $names = @([regex]::Matches($text, "_UpdateHeadset (\S+)") | Select-Object -First 6 | ForEach-Object { $_.Groups[1].Value })
        if (@($names | Where-Object { $_ -eq "Player1" }).Count -gt 1) { $script:twice += "after step $i rows: $($names -join ' ')" }
        $row
    }
    $null = Step 1
    Send 2 @("LEFT", "wait 1500", "DOWN", "wait 1200", "DOWN", "wait 1200", "A")
    Until "Player2 ready at LW" 15 { (LogFrom 1 $from[1]) -match "data = P=2;USER_NAME=Player2" }
    for ($i = 2; $i -le 4; $i++) { if ((Step $i) -eq 4) { break } }
    Send 1 @("shot p_02_walk", "wait 300", "A")
    $expected = if ($Format -eq "3") { "1 4" } else { "1 3 4" }   # 5 on 5: RW, RD (LW is taken), LD; 3 on 3: RW, LD
    Verdict "Player1's walk RW > LD ($expected)" (($rows -join " ") -eq $expected) "rows $($rows -join ' ')"
    Verdict "no player in two rows of Player1's side select" ($twice.Count -eq 0) ($twice -join "; ")
    Until "Player1 ready at LD" 15 { (LogFrom 1 $p1) -match "data = P=4;USER_NAME=Player1" }
    Send 3 @("RIGHT", "wait 1500", "A")
    Pause 3
    Shots "03_lineup"
    Send 2 @("A"); Send 3 @("A")   # captains: Ready Team
    Say "lineup 2 v 1 (Player2 LW, Player1 LD; Player3 C), captains ready"
    $end = $clock.Elapsed.TotalSeconds + 150; $skip = 0; $loaded = $false; $played = $false
    while ($clock.Elapsed.TotalSeconds -lt $end) {
        $down = Down
        if ($down.Count) { Say "Player$($down -join ', Player') down"; break }
        if (-not $loaded -and (Blaze "All players are done loading")) { $loaded = $true; Say "All players are done loading" }
        if ($loaded -and (Blaze "game \d+: play started")) { $played = $true; Say "play started"; break }
        # A skips the intro, but only on copies not yet at their first faceoff (src/online/lobby_positions.cpp
        # logs it): presses after that open the pause menu, and one run walked into a mutual quit.
        $onIce = @(1..3 | Where-Object { (LogFrom $_ 0) -match "\[lineup\] first faceoff" })
        if ($loaded -and $onIce.Count -eq 3) { $played = $true; Say "play started (every copy at its first faceoff)"; break }
        if ($loaded -and $clock.Elapsed.TotalSeconds - $skip -ge 2) { foreach ($n in 1..3) { if ($onIce -notcontains $n) { Send $n @("A") } }; $skip = $clock.Elapsed.TotalSeconds }
        Pause 1
    }
    # Play on (the copies skate their CPUs and humans with no input) and stay identical.
    $playEnd = $clock.Elapsed.TotalSeconds + $(if ($played) { $PlaySeconds } else { 0 })
    while ($clock.Elapsed.TotalSeconds -lt $playEnd -and -not (Down).Count) { Start-Sleep -Seconds 1 }
    $down = Down
    Shots "04_end"
    Pause 2
    Verdict "every copy up" ($down.Count -eq 0) $(if ($down.Count) { "Player$($down -join ', Player') down" })
    Verdict "All players are done loading" $loaded
    Verdict "play started" $played
    # Each copy's starting lineup (src/online/lobby_positions.cpp): everyone controls the player of
    # the position they readied at (players reported picking C and playing G). With Club Rules on the
    # game's own lobby exchange holds them there from their join-order entry, so only the player counts.
    $want = @{ "=Player1" = 12; "=Player2" = 0; "=Player3" = 1 }
    foreach ($n in 1..3) {
        $lines = @([regex]::Matches((LogFrom $n 0), "\[lineup\] first faceoff team \d:.*") | ForEach-Object { $_.Value })
        $bad = @($want.Keys | Where-Object { -not ($lines -match ([regex]::Escape($_) + "\(owner [0-9A-F]+, held to $($want[$_])\)")) })
        Verdict "Player$n's lineup (Player1 LD, Player2 LW, Player3 C)" ($lines.Count -ge 2 -and $bad.Count -eq 0) ($lines -join " | ")
    }
    $ok = $true
} catch {
    Say "stopped: $_"
} finally {
    & (Join-Path $PSScriptRoot "online_test.ps1") -Stop | Out-Null
    # -Stop only stops games under this checkout; an -Exe from elsewhere is stopped here.
    foreach ($id in $pids.Values) { Stop-Process -Id $id -Force -ErrorAction SilentlyContinue }
    Start-Sleep -Seconds 2
    if ($Lock) { Remove-Item $Lock -ErrorAction SilentlyContinue }
    foreach ($n in 1..3) {
        $d = Join-Path $ol "p$n"
        $fatal = Select-String -Path (LogOf $n) -Pattern "\[FATAL\].*" -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($fatal) { Add-Content $summary "Player$n $($fatal.Matches[0].Value)" }
        Copy-Item (LogOf $n) $Out -ErrorAction SilentlyContinue
        foreach ($png in Get-ChildItem (Join-Path $d "p_*.png") -ErrorAction SilentlyContinue) {
            Move-Item $png.FullName (Join-Path $Out ("p$n" + $png.Name.Substring(1))) -Force
        }
    }
    Copy-Item $blazeLog $Out -ErrorAction SilentlyContinue
    # The copies' per-tick digests, each against Player1's, from kickoff (tools\digest_compare.py).
    $digests = @(1..3 | ForEach-Object { Get-ChildItem (Join-Path $ol "p$_") -Filter "probe_digest_*.csv" -ErrorAction SilentlyContinue | Sort-Object LastWriteTime | Select-Object -Last 1 })
    if ($ok -and @($digests | Where-Object { $_ }).Count -eq 3) {
        foreach ($n in 2, 3) {
            $file = Join-Path $Out "digest_p1_p$n.txt"
            py (Join-Path $repo "tools\digest_compare.py") $digests[0].FullName $digests[$n - 1].FullName | Set-Content $file
            $text = Get-Content $file
            $first = $text | Select-String -Pattern "first differing tick|identical on every" | Select-Object -First 1
            $kick = $text | Select-String -Pattern "kickoff: (\d+)" | Select-Object -First 1
            $same = [bool]($text -match "identical on every") -or ($kick -and -not @($text | Select-String -Pattern "^\s+(\d+)\.\.\d+: DIFFER" |
                Where-Object { [int]$_.Matches[0].Groups[1].Value -ge [int]$kick.Matches[0].Groups[1].Value }).Count)
            Verdict "Player1 and Player$n identical from kickoff ($(Split-Path $file -Leaf))" $same $(if ($first) { $first.Line })
        }
    } elseif ($ok) { Verdict "every copy wrote probe digests" $false }
    Verdict "run completed" $ok
    $pass = @($verdicts | Where-Object { $_ -like "FAIL*" }).Count -eq 0
    Add-Content -Path $summary -Value (@("", "result: $(if ($pass) { 'PASS' } else { 'FAIL' }) in $([int]$clock.Elapsed.TotalSeconds) s") + $verdicts)
    Write-Host "[three-humans] result: $(if ($pass) { 'PASS' } else { 'FAIL' }) ($summary)"
}
if (-not $ok) { exit 1 }
