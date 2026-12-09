# A Versus player away from the controller is not matched again after a team select split
# (tools/blazeserver ServerGame.NoteTeamSelectSplit), with real game copies: the local servers and
# three copies (scripts\e2e\online_test.ps1 -Count 3, peer-hosted Versus as on prod), driven by the
# scripted pads (src/dev_pad.cpp). One of Player1/Player2 (-Away) searches Ranked Versus and is then idle;
# the other searches, they are matched, and the other backs out of team select (B, Yes); Player3 then
# searches. The away player must not be matched with Player3 or search again; the one who left is
# matched with Player3. A guest left behind is checked for its refused automatic search, a host for
# its lobby staying unfilled (Blaze picks the host; -Away 1 and 2 cover both on this rig).
#
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\versus_afk_queue.ps1 -Out <dir> -GameRoot <game>
#   -Exe <path>      game program, relative to the repo (default: the optimized build)
#   -GameRoot <dir>  game files; its _mods must come from this checkout's tools\content\ui_patch.py
#   -Away <1|2>      the idle player (default 1)
#   -Probe "a,b,c"   Player1 only: from the main menu, press each (dev-pad lines) and shoot, then stop
#   -Budget <s>      abort after this many seconds (default 600)
# Writes <Out>\summary.txt (steps and PASS/FAIL verdicts), shots\p<N>_*.png, nhllegacy_p<N>.log, blaze.log.
param(
    [Parameter(Mandatory = $true)][string]$Out,
    [string]$Exe = "out\build\win-amd64-vk-opt\nhllegacy.exe",
    [string]$GameRoot = "",
    [string]$Probe = "",
    [ValidateSet(1, 2)][int]$Away = 1,
    [string]$LeavePresses = "B,wait 2500,shot p_02b_leave_prompt,UP,wait 600,A",
    [int]$Budget = 600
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
    $line = "[versus-afk {0,4}s] {1}" -f [int]$clock.Elapsed.TotalSeconds, $s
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
function BlazeText { try { $f = [IO.File]::Open($blazeLog, "Open", "Read", "ReadWrite, Delete"); try { (New-Object IO.StreamReader $f).ReadToEnd() } finally { $f.Dispose() } } catch { "" } }
function Blaze([string]$pattern) { (BlazeText) -match $pattern }
function Draws([int]$n) { $m = LogMatch (LogOf $n) "draws/frame=(\d+)" -Last; if ($m) { [int]$m.Groups[1].Value } else { 0 } }
function Until([string]$what, [int]$max, [scriptblock]$cond) {
    $end = $clock.Elapsed.TotalSeconds + $max
    while (-not (& $cond)) {
        if ($clock.Elapsed.TotalSeconds -ge $end) { Shots "99_stuck"; Pause 2; throw "no $what after $max s" }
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

Set-Content -Path $summary -Value ("versus_afk_queue.ps1 at {0:yyyy-MM-dd HH:mm:ss}, exe {1}, game {2}" -f (Get-Date), $Exe, $GameRoot)
$ok = $false
try {
    foreach ($n in 1..3) { Remove-Item (Join-Path $ol "p$n\*.png"), (LogOf $n) -ErrorAction SilentlyContinue }
    $env:NHL_FPS_CAP = "60"
    $env:NHL_APT_TRACE = "1"         # the menu gates
    $env:NHL_FAST_BOOT = "4"
    $env:NHL_LOG_ASSET_OPENS = "1"   # the screens the steps wait for
    $env:NHL_TEST_LIGHT = "1"        # lighter copies (scripts\e2e\online_local.ps1)
    & (Join-Path $PSScriptRoot "online_test.ps1") -Count 3 -Exe $Exe -GameRoot $GameRoot | Out-Null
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
    $firstRun = @{ 1 = -9; 2 = -9; 3 = -9 }
    Until "all signed in" 120 {
        foreach ($n in 1..3) {
            if ((Blaze "Player$($n): logged in") -or -not (LogMatch (LogOf $n) "selectexperience\.big")) { continue }
            if ($clock.Elapsed.TotalSeconds - $firstRun[$n] -ge 3) { Send $n @("A"); $firstRun[$n] = $clock.Elapsed.TotalSeconds }
        }
        @(1..3 | Where-Object { -not (Blaze "Player$($_): logged in") }).Count -eq 0
    }
    Until "all at the welcome" 30 { @(1..3 | Where-Object { (LogFrom $_ 0) -notmatch "\[asset-open\] \S*\\welcomebackscreen\.big[\s\S]*onAnimateInComplete" }).Count -eq 0 }
    Go "all in the main menu" 1, 2, 3 @("A") "Flow menu change: true"
    if ($Probe) {
        Send 1 @("wait 1500", "shot p_00_main")
        $i = 0
        foreach ($b in $Probe -split ",") { $i++; Send 1 @($b, "wait 3500", ("shot p_00_{0:D2}_{1}" -f $i, ($b -replace '[ :]', '_'))) }
        Pause (6 + 4 * @($Probe -split ",").Count)
        throw "probed ($Probe)"
    }
    # Play > Online (3 down) > Online Versus Play (1 down): Ranked Quick Match is the selected tile.
    # Held presses with time between them: a tap during a menu transition is dropped.
    $toVersus = @("wait 3000", "A 150", "wait 2500", "DOWN 150", "wait 1500", "DOWN 150", "wait 1500", "DOWN 150", "wait 1500",
                  "A 150", "wait 2500", "DOWN 150", "wait 1500", "A 150")
    function ToSearch([int[]]$who) {
        Go "Online Versus Play: Player$($who -join ', Player')" $who $toVersus "\[asset-open\] \S*\\matchmakingscreen\.big[\s\S]*onAnimateInComplete" 50
        Pause 4
    }
    function Searches([int]$n) { ([regex]::Matches((BlazeText), "Player$($n): searching \(mode 1")).Count }

    # The away player and the one who backs out (-Away); Player3 searches afterwards.
    $away = $Away; $leaver = 3 - $Away
    ToSearch 1, 2
    Shots "01_versus_screen"
    Send $away @("A")
    Until "Player$away searching" 20 { (Searches $away) -ge 1 }
    Send $leaver @("A")
    Until "Player1 and Player2 matched" 30 { Blaze "match: Player[12] \(host\) vs Player[12]" }
    $awayHosts = Blaze "match: Player$away \(host\)"
    Say "Player$away (away) is the $(if ($awayHosts) { 'host' } else { 'guest' })"
    Pause 15
    Shots "02_team_select"
    # The leaver backs out of team select (B, Yes); the away player presses nothing from here on.
    # A lost pad write drops the whole batch: send it again until its shot shows in the log.
    $at = LogSize $leaver
    for ($try = 1; (LogFrom $leaver $at) -notmatch "\[dev-pad\] shot \S*p_02b_leave_prompt"; $try++) {
        if ($try -gt 3) { Shots "99_stuck"; Pause 2; throw "Player$leaver never left team select" }
        Send $leaver @($LeavePresses -split ",")
        Pause 6
    }
    # At most 10 s for the fix's log line, so a server without the fix still gets to the checks below.
    for ($i = 0; $i -lt 20 -and -not (Blaze "Versus split in team select"); $i++) { Pause 0.5 }
    $split = [regex]::Match((BlazeText), "Versus split in team select \((\S+) (\S+)\), (\S+) is not searched for again")
    Say "split: $($split.Value)"
    Verdict "Player$away is the one left behind" ($split.Groups[3].Value -eq "Player$away") $split.Value
    Pause 1
    Shots "03_after_split"
    if (-not $awayHosts) {
        # A guest whose host backed out shows "Your opponent has left the match." (OK) and waits. On prod the
        # one left behind searched again ~5 s after the split; do that here (OK, A, Search) and the search
        # must be refused (the game's popup is shot).
        Pause 2
        Shots "03b_guest_left_behind"
        Verdict "Player$away's game does not search by itself" ((Searches $away) -eq 1)
        $at = LogSize $away
        for ($try = 1; (LogFrom $away $at) -notmatch "\[asset-open\] \S*\\matchmakingscreen\.big[\s\S]*onAnimateInComplete"; $try++) {
            if ($try -gt 6) { Shots "99_stuck"; Pause 2; throw "Player$away never got back to Online Versus Play" }
            Send $away @("A 150")
            Pause 3
        }
        Pause 2
        Send $away @("A 150")
        Until "Player$away's quick search after the split, refused" 15 { Blaze "Player$($away): search refused" }
        $refused = [regex]::Match((BlazeText), "Player$($away): search refused, it followed a team select split by (\S+) s").Groups[1].Value
        Verdict "Player$away's search right after the split refused" $true "$refused s after the split"
        Pause 3
        Shots "03c_refused_popup"
    }
    Pause 8
    Shots "04_away_after_split"
    $awaySearches = Searches $away
    # Player3 searches: it must not be matched with the away player.
    ToSearch 3
    Send 3 @("A")
    Until "Player3 searching" 20 { (Searches 3) -ge 1 }
    Pause 20
    Shots "05_player3_waiting"
    Verdict "Player3 not matched with the away Player$away" (-not (Blaze "match: Player[$away$(3)] \(host\) vs Player[$away$(3)]|Player3 joins open game"))
    Verdict "Player$away not searching again" ((Searches $away) -eq $awaySearches) "searches $awaySearches -> $(Searches $away)"
    # The leaver dismisses its "opponent has left" box and searches again: the two active players meet.
    $from = Searches $leaver
    # OK leads back to the Online menu (Online Versus Play selected): A opens it, A searches.
    # A press can be lost (written while the game empties the pad file): press again until the screen shows.
    $at = LogSize $leaver
    for ($try = 1; (LogFrom $leaver $at) -notmatch "\[asset-open\] \S*\\matchmakingscreen\.big[\s\S]*onAnimateInComplete"; $try++) {
        if ($try -gt 6) { Shots "99_stuck"; Pause 2; throw "Player$leaver never got back to Online Versus Play" }
        Send $leaver @("A 150")
        Pause 4
    }
    Say "Player$leaver back at Online Versus Play"
    Pause 4
    Send $leaver @("A 150")
    Until "Player$leaver searching again" 30 { (Searches $leaver) -gt $from }
    Until "Player$leaver and Player3 matched" 30 { Blaze "match: Player[$leaver$(3)] \(host\) vs Player[$leaver$(3)]|Player$leaver joins open game" }
    Verdict "Player$leaver and Player3 matched" (-not (Blaze "match: Player[$away$(3)] \(host\) vs Player[$away$(3)]"))
    Pause 12
    Shots "07_end"
    Verdict "Player$away still not searching (end)" ((Searches $away) -eq $awaySearches)
    Pause 2
    $ok = $true
}
catch { Say "ERROR: $_" }
finally {
    $shots = Join-Path $Out "shots"
    New-Item -ItemType Directory -Force $shots | Out-Null
    foreach ($n in 1..3) {
        Get-ChildItem (Join-Path $ol "p$n") -Filter "*.png" -ErrorAction SilentlyContinue | ForEach-Object { Copy-Item $_.FullName (Join-Path $shots ("p{0}_{1}" -f $n, $_.Name)) }
        Copy-Item (LogOf $n) (Join-Path $Out "nhllegacy_p$n.log") -ErrorAction SilentlyContinue
    }
    Copy-Item $blazeLog (Join-Path $Out "blaze.log") -ErrorAction SilentlyContinue
    & (Join-Path $PSScriptRoot "online_test.ps1") -Stop | Out-Null
    # -Stop only stops games under this checkout; an -Exe from elsewhere is stopped here.
    $exeFull = [IO.Path]::GetFullPath((Join-Path $repo $Exe))
    Get-Process nhllegacy -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exeFull } | Stop-Process -ErrorAction SilentlyContinue
    foreach ($v in $verdicts) { Say $v }
    Say $(if ($ok -and -not ($verdicts -match "^FAIL")) { "RESULT PASS" } else { "RESULT FAIL" })
}
