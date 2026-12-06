# Four humans on one side of an EASHL 3 on 3 lobby session (OTP Club Rules on, Skaters 3): Player2
# readies at C, Player3 at LW, Player4 at LD, then Player1 must get onto the side and ready at G.
# Before the side select's GetNextFreePositionIdx checked the 3 on 3 rules (tools/content/ui_patch.py
# SIDE_SELECT_FREE_ROW_HEAD), a player moving onto a side with C and LW taken started at RW, which
# the rules refuse, and stayed in the middle: neither the third nor the fourth player got on.
# Starts the local servers and four copies (scripts/e2e/online_test.ps1 -Otp -Count 4) and drives them
# with the scripted pads (src/dev_pad.cpp), as scripts/e2e/three_humans.ps1 does; a fresh profile is
# pressed through the game's first-run questions. A full side's rows show the positions nobody may
# take crossed out (the 03 and 04 screenshots).
#
#   powershell -ExecutionPolicy Bypass -File scripts/e2e/four_on_a_side.ps1 -Out <dir> -GameRoot <game> -Format 3
#   -Exe <path>      game program, relative to the repo (default: the optimized build)
#   -GameRoot <dir>  game files; its _mods must come from this checkout's tools/content/ui_patch.py
#   -Lock <file>     game window lock (default D:/rinkside-wt/game-run.lock)
# <Out>/summary.txt ends with PASS/FAIL per check; screenshots and logs land in <Out>.
param(
    [Parameter(Mandatory = $true)][string]$Out,
    [string]$Exe = "out\build\win-amd64-vk-opt\nhllegacy.exe",
    [string]$GameRoot = "",
    [ValidateSet("5", "3")][string]$Format = "5",
    [string]$Lock = "D:\rinkside-wt\game-run.lock",
    [int]$Budget = 420,
    [int]$Light = 1
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$ol = Join-Path $repo "out\online-local"
$blazeLog = Join-Path $repo "out\online-test\blaze\blaze.log"
if (-not $GameRoot) { $GameRoot = Join-Path (Split-Path (Join-Path $repo $Exe)) "game" }
New-Item -ItemType Directory -Force $Out | Out-Null
. (Join-Path $PSScriptRoot "logscan.ps1")
$summary = Join-Path $Out "summary.txt"
$clock = [Diagnostics.Stopwatch]::StartNew()
function Say([string]$s) {
    $line = "[four-on-a-side {0,4}s] {1}" -f [int]$clock.Elapsed.TotalSeconds, $s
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
function Shots([string]$name) { foreach ($n in 1..4) { Send $n @("shot p_$name") } }
function Down { @(1..4 | Where-Object { (LogMatch (LogOf $_) "\[FATAL\]") -or -not (Get-Process -Id $pids[$_] -ErrorAction SilentlyContinue) }) }

if ($Lock) {
    # Its folder first (otherwise every attempt fails as if held), and a deadline: a rig that
    # crashed leaves the file behind.
    if (Split-Path $Lock) { New-Item -ItemType Directory -Force (Split-Path $Lock) | Out-Null }
    $lockEnd = (Get-Date).AddHours(2)
    while ($true) {
        try { New-Item -ItemType File $Lock -ErrorAction Stop | Out-Null; break }
        catch {
            if ((Get-Date) -gt $lockEnd) { throw "lock $Lock held for 2 h (delete it if no rig runs)" }
            Write-Host "[four-on-a-side] waiting for $Lock"; Start-Sleep -Seconds 15
        }
    }
}
Set-Content -Path $summary -Value ("four_on_a_side.ps1 -Format {0} at {1:yyyy-MM-dd HH:mm:ss}, exe {2}, game {3}" -f $Format, (Get-Date), $Exe, $GameRoot)
$ok = $false
$pids = @{}
try {
    foreach ($n in 1..4) { Remove-Item (Join-Path $ol "p$n\*.png"), (Join-Path $ol "p$n\probe_digest_*.csv"), (LogOf $n) -ErrorAction SilentlyContinue }
    $env:NHL_FPS_CAP = "60"
    $env:NHL_APT_TRACE = "1"   # the menu gates and the side select's row trace
    $env:NHL_FAST_BOOT = "4"
    $env:NHL_LOG_ASSET_OPENS = "1"   # the screens the steps wait for
    $env:NHL_TEST_LIGHT = "$Light"   # lighter copies (scripts\e2e\online_local.ps1)
    $env:NHL_PROBE = "1"             # per-tick digests: the copies must stay identical
    if ($Format -eq "3") { $env:NHL_TEST_SKATERS = "3" }   # only Player1 makes a session
    & (Join-Path $PSScriptRoot "online_test.ps1") -Otp -Count 4 -Exe $Exe -GameRoot $GameRoot | Out-Null
    foreach ($p in Get-CimInstance Win32_Process -Filter "Name='nhllegacy.exe'") {
        foreach ($n in 1..4) { if ($p.CommandLine -like "*online-local\p$n\user*") { $pids[$n] = $p.ProcessId } }
    }
    Say "started"
    # A at the language picker until the legal screen, then START at the title (its draw count).
    $last = @{ 1 = -9; 2 = -9; 3 = -9; 4 = -9 }
    Until "past the title" 150 {
        foreach ($n in 1..4) {
            if (-not (LogMatch (LogOf $n) "\[db-open\] db\\nhlng\.db")) { Send $n @("A 100"); continue }
            $d = Draws $n
            if ($d -ge 55 -and $d -lt 85 -and $clock.Elapsed.TotalSeconds - $last[$n] -ge 3) { Send $n @("START"); $last[$n] = $clock.Elapsed.TotalSeconds }
        }
        @(1..4 | Where-Object { (Draws $_) -lt 85 }).Count -eq 0
    }
    # A fresh profile (Player4) answers the first-run questions first: A through them.
    $nudge = 0
    Until "all signed in" 180 {
        $left = @(1..4 | Where-Object { -not (Blaze "Player$($_): logged in") })
        if ($clock.Elapsed.TotalSeconds - $nudge -ge 4) { foreach ($n in $left) { Send $n @("A") }; $nudge = $clock.Elapsed.TotalSeconds }
        $left.Count -eq 0
    }
    Until "all at the welcome" 30 { @(1..4 | Where-Object { (LogFrom $_ 0) -notmatch "\[asset-open\] \S*\\welcomebackscreen\.big[\s\S]*onAnimateInComplete" }).Count -eq 0 }
    Go "all in the main menu" 1, 2, 3, 4 @("A") "Flow menu change: true"
    # Main menu: Play, Leaderboards, Lobby (2 down) > the room list > Team Play Lobby (the first room).
    Press 1, 2, 3, 4 "DOWN" "mainMenuItems::handleEvent"
    Pause 1   # a second DOWN sent at once was dropped now and then (the copy opened Leaderboards)
    Press 1, 2, 3, 4 "DOWN" "mainMenuItems::handleEvent"
    Go "the room list" 1, 2, 3, 4 @("wait 500", "A") "\[asset-open\] \S*\\roomlistscreen\.big[\s\S]*onAnimateInComplete"
    Go "in the room" 1, 2, 3, 4 @("wait 1500", "A") "\[asset-open\] \S*\\lobby\\room\.big[\s\S]*onAnimateInComplete"
    $from = @{ 1 = (LogSize 1); 2 = (LogSize 2); 3 = (LogSize 3); 4 = (LogSize 4) }
    Go "Player1's create session screen" 1 @("X") "\[asset-open\] \S*\\createsessionscreen\.big[\s\S]*onAnimateInComplete"
    Send 1 @("shot p_01_create", "wait 300", "A")
    Until "session created" 30 { Blaze "Player1: (createGame|resetDedicatedServer)" }
    foreach ($n in 2, 3, 4) {   # the room's list: Player1 (in a game) first > Join Game Session > OK
        Go "Player$n's game menu" $n @("wait 2000", "A") "\[asset-open\] \S*\\actionpopup\.big"
        Go "Player$n's join prompt" $n @("A") "Flow popup change: true"
        Send $n @("A")
        Until "Player$n joined" 30 { Blaze "Player$($n): connection to Player$($n) CONNECTED" }
    }
    Until "all at side select" 40 { @(1..4 | Where-Object { (LogFrom $_ $from[$_]) -notmatch "\[asset-open\] \S*\\nhlsideselectscreen\.big[\s\S]*onAnimateInComplete" }).Count -eq 0 }
    # Four on the left: Player2 C, Player3 LW, Player4 LD ready, then Player1 goes to G.
    function Row([int]$n, [long]$at) {
        $sel = [regex]::Matches((LogFrom $n $at), "m_highlightedrow = (\d+)")
        if ($sel.Count) { [int]$sel[$sel.Count - 1].Groups[1].Value } else { -1 }
    }
    function MoveTo([int]$n, [int]$row) {
        $at = LogSize $n
        Send $n @("LEFT", "wait 1500")
        Pause 2
        for ($i = 0; $i -lt 8; $i++) {
            $r = Row $n $at
            if ($r -eq $row) { break }
            Send $n @(if ($r -gt $row) { "UP" } else { "DOWN" })
            Pause 1.3
        }
        $r = Row $n $at
        Say "Player$n at row $r (wanted $row)"
        $r
    }
    function ReadyAt([int]$n, [int]$row) {
        $got = MoveTo $n $row
        $at = LogSize 1
        Send $n @("A")
        $end = $clock.Elapsed.TotalSeconds + 12
        while ($clock.Elapsed.TotalSeconds -lt $end -and (LogFrom 1 $at) -notmatch "data = P=$row;USER_NAME=Player$n") { Pause 0.5 }
        $ok = (LogFrom 1 $at) -match "data = P=$row;USER_NAME=Player$n"
        Say "Player$n ready at row $row : $ok (cursor $got)"
        $ok
    }
    $r2 = ReadyAt 2 0
    $r3 = ReadyAt 3 2
    $r4 = ReadyAt 4 4
    Shots "03_three_ready"
    $g = ReadyAt 1 5
    Pause 2
    Shots "04_goalie"
    Verdict "Player2 ready at C" $r2
    Verdict "Player3 ready at LW" $r3
    Verdict "Player4 ready at LD" $r4
    Verdict "Player1 (4th on the side) ready at G" $g
    $ok = $true
} catch {
    Say "stopped: $_"
} finally {
    & (Join-Path $PSScriptRoot "online_test.ps1") -Stop | Out-Null
    foreach ($id in $pids.Values) { Stop-Process -Id $id -Force -ErrorAction SilentlyContinue }
    Start-Sleep -Seconds 2
    if ($Lock) { Remove-Item $Lock -ErrorAction SilentlyContinue }
    foreach ($n in 1..4) {
        $d = Join-Path $ol "p$n"
        Copy-Item (LogOf $n) $Out -ErrorAction SilentlyContinue
        foreach ($png in Get-ChildItem (Join-Path $d "p_*.png") -ErrorAction SilentlyContinue) {
            Move-Item $png.FullName (Join-Path $Out ("p$n" + $png.Name.Substring(1))) -Force
        }
    }
    Verdict "run completed" $ok
    Add-Content -Path $summary -Value $verdicts
}
