# The online player card (Team Play lobby header): the player's Online Team Play line, W-L-OTL with
# points in place of Rank and the player level as LVL (src/online/otp_card.cpp,
# src/branding_assets.cpp WithOtpPlayerCard, tools/blazeserver EashlStats.TeamPlayLine, the match
# server's /api/players/<name>/otp). End to end on this PC:
#   1. a throwaway PostgreSQL cluster (-PgBin), the local servers with the Blaze API on
#      (online_test.ps1 -BlazeApi -Database) and two copies signed in as Player1 / Player2
#   2. Player1 gets five seeded team games as the servers store them: unranked (no Team Play
#      game is ranked), three with Club Rules on (gameType5, in eashl_games, as a real Team Play
#      lobby match reports) and two with it off (gameType3) (skater W, skater L, skater loss in
#      overtime, goalie W, goalie overtime loss; 7 points), and two that must not count (5 goals
#      each): a game nobody finished (gendphase 1) and one Player1 quit -> 5 GP, 2-1-2, 7 PTS.
#      Its goals and assists apart (the EASHL scorer banner): 4 G, 3 A.
#      Its player level (EashlStats.Level): the counted games from EashlLevelSince (default
#      2026-12-13) give 305 + 255 + 295 + 200 = 1055 XP (the skater loss of 2026-12-01 is before it
#      and gives none; a grade over 100 counts 100) -> level 3, 235 of 440 XP.
#      Player2 has none -> 0 GP, 0-0-0, 0 PTS, 0 G, 0 A, level 1, 0 of 400 XP.
#   3. the match server answers both lines; both copies go to EASHL > Lobby > Team Play Lobby and
#      their cards load the lines (game logs) and show them (screenshots p1_room, p2_room)
#   -ServerOnly: steps 1-3 without the game (known_users rows stand in for the sign-ins): the
#   server path in under a minute.
#
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\otp_card.ps1 -Out <dir> [-GameRoot <game>]
#   -Exe <path>      game program, relative to the repo (default: the dev build)
#   -PgBin <dir>     PostgreSQL bin folder (initdb, pg_ctl, createdb, psql)
#   -Lock <file>     game window lock (default D:\rinkside-wt\game-run.lock)
# <Out>\summary.txt ends with PASS/FAIL per check.
param(
    [Parameter(Mandatory = $true)][string]$Out,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [string]$GameRoot = "",
    [string]$PgBin = "C:\Users\vezin\Downloads\pgsql-portable\pgsql\bin",
    [int]$PgPort = 55433,
    [switch]$ServerOnly,
    [string]$Lock = "D:\rinkside-wt\game-run.lock",
    [int]$Budget = 420
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$ol = Join-Path $repo "out\online-local"
$blazeLog = Join-Path $repo "out\online-test\blaze\blaze.log"
if (-not $GameRoot) { $GameRoot = Join-Path (Split-Path (Join-Path $repo $Exe)) "game" }
New-Item -ItemType Directory -Force $Out | Out-Null
$Out = (Resolve-Path $Out).Path
. (Join-Path $PSScriptRoot "logscan.ps1")
$summary = Join-Path $Out "summary.txt"
$clock = [Diagnostics.Stopwatch]::StartNew()
function Say([string]$s) {
    $line = "[otp-card {0,4}s] {1}" -f [int]$clock.Elapsed.TotalSeconds, $s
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
        if ($clock.Elapsed.TotalSeconds -ge $end) {
            if (-not $ServerOnly) { foreach ($n in 1..2) { Send $n @("shot p_99_stuck") } }
            throw "no $what after $max s"
        }
        Pause 0.5
    }
    Say $what
}
function Go([string]$what, [int[]]$who, [string[]]$press, [string]$until, [int]$max = 30) {
    $from = @{}
    foreach ($n in $who) { $from[$n] = LogSize $n; Send $n $press }
    Until $what $max { @($who | Where-Object { (LogFrom $_ $from[$_]) -notmatch $until }).Count -eq 0 }
}
function Press([int]$n, [string]$button, [string]$handled) {
    for ($try = 1; ; $try++) {
        $from = LogSize $n
        Send $n @($button)
        $end = $clock.Elapsed.TotalSeconds + 0.8
        while ($clock.Elapsed.TotalSeconds -lt $end -and (LogFrom $n $from) -notmatch $handled) { Start-Sleep -Milliseconds 100 }
        if ((LogFrom $n $from) -match $handled) { break }
        if ($try -ge 10) { throw "Player$n never took $button" }
    }
}
# EASHL > Lobby > Team Play Lobby, from the welcome screen.
function ToRoom([int]$n) {
    Until "Player$n at the welcome" 60 { (LogFrom $n 0) -match "\[asset-open\] \S*\\welcomebackscreen\.big[\s\S]*onAnimateInComplete" }
    Go "Player$n in the main menu" $n @("A") "Flow menu change: true"
    Press $n "DOWN" "mainMenuItems::handleEvent"
    Pause 1
    Press $n "DOWN" "mainMenuItems::handleEvent"
    Go "Player$n at the room list" $n @("wait 500", "A") "\[asset-open\] \S*\\roomlistscreen\.big[\s\S]*onAnimateInComplete"
    Go "Player$n in the room" $n @("wait 1500", "A") "\[asset-open\] \S*\\lobby\\room\.big[\s\S]*onAnimateInComplete"
}

# PostgreSQL: a fresh cluster in <Out>\pg, trust auth, database rinkside.
$pgData = Join-Path $Out "pg"
$connection = "Host=127.0.0.1;Port=$PgPort;Username=postgres;Database=rinkside"
function Sql([string]$sql) {
    $o = & (Join-Path $PgBin "psql.exe") -h 127.0.0.1 -p $PgPort -U postgres -d rinkside -v ON_ERROR_STOP=1 -tA -c $sql 2>&1
    if ($LASTEXITCODE) { throw "psql: $o" }
    return ($o -join "`n").Trim()
}
function StartPg {
    Remove-Item -Recurse -Force $pgData -ErrorAction SilentlyContinue
    & (Join-Path $PgBin "initdb.exe") -D $pgData -U postgres -A trust -E UTF8 *> (Join-Path $Out "initdb.log")
    if ($LASTEXITCODE) { throw "initdb failed (initdb.log)" }
    # Not through a pipe, and not waited for: the server is pg_ctl's child, and both a pipe it
    # inherits and Start-Process -Wait (which waits for children) would hold the rig.
    Start-Process -FilePath (Join-Path $PgBin "pg_ctl.exe") -WindowStyle Hidden -ArgumentList @(
        "start", "-D", "`"$pgData`"", "-o", "`"-p $PgPort`"", "-l", "`"$(Join-Path $Out 'pg.log')`"") | Out-Null
    $end = (Get-Date).AddSeconds(30)
    do {
        Start-Sleep -Milliseconds 500
        & (Join-Path $PgBin "pg_isready.exe") -h 127.0.0.1 -p $PgPort *> $null
    } while ($LASTEXITCODE -and (Get-Date) -lt $end)
    if ($LASTEXITCODE) { throw "postgres not ready after 30 s (pg.log)" }
    & (Join-Path $PgBin "createdb.exe") -h 127.0.0.1 -p $PgPort -U postgres rinkside
    if ($LASTEXITCODE) { throw "createdb failed" }
}
function StopPg {
    & (Join-Path $PgBin "pg_ctl.exe") stop -D $pgData -m fast *> $null
}
function Get-Json([string]$url) {
    try { Invoke-RestMethod -Uri $url -TimeoutSec 10 } catch {
        $code = $_.Exception.Response.StatusCode.value__
        [pscustomobject]@{ error = "$code $($_.Exception.Message)" }
    }
}
function LineText($j) { if ($j.error) { $j.error } else { "$($j.games) GP $($j.wins)-$($j.losses)-$($j.otl) $($j.points) PTS" } }

# Player1's games. Report columns as the game sends them (Database.CollectColumns): post 0 goalie,
# 4 centre, 3 left wing; swin/gwin a win; got a goalie's overtime loss; gendphase 0 = played to the
# end. games.gtyp = the report's game type (gameType3 Team Play with Club Rules off, gameType5 Club
# Rules on or a club game), games.rank = ranked (never for Team Play), ovrt/shoo = went to overtime /
# a shootout.
function Seed([long]$p1) {
    Sql @"
ALTER TABLE reports_otp ADD COLUMN IF NOT EXISTS post BIGINT, ADD COLUMN IF NOT EXISTS swin BIGINT,
  ADD COLUMN IF NOT EXISTS gwin BIGINT, ADD COLUMN IF NOT EXISTS got BIGINT, ADD COLUMN IF NOT EXISTS sgls BIGINT,
  ADD COLUMN IF NOT EXISTS sass BIGINT, ADD COLUMN IF NOT EXISTS quit BIGINT, ADD COLUMN IF NOT EXISTS disc BIGINT,
  ADD COLUMN IF NOT EXISTS gendphase BIGINT, ADD COLUMN IF NOT EXISTS shit BIGINT,
  ADD COLUMN IF NOT EXISTS sovr BIGINT, ADD COLUMN IF NOT EXISTS govr BIGINT, ADD COLUMN IF NOT EXISTS gsav BIGINT,
  ADD COLUMN IF NOT EXISTS gso BIGINT;
ALTER TABLE games ADD COLUMN IF NOT EXISTS rank BOOLEAN, ADD COLUMN IF NOT EXISTS ovrt BIGINT,
  ADD COLUMN IF NOT EXISTS shoo BIGINT;
INSERT INTO games (game_id, gtyp, rank, ovrt, shoo) VALUES
  (9001, 'gameType5', FALSE, 0, 0), (9002, 'gameType3', FALSE, 0, 0), (9003, 'gameType5', FALSE, 1, 0),
  (9004, 'gameType3', FALSE, 0, 0), (9005, 'gameType5', FALSE, 0, 1),
  (9007, 'gameType5', FALSE, 0, 0), (9008, 'gameType5', FALSE, 0, 0);
INSERT INTO eashl_games (game_id, created) VALUES (9001, 0), (9003, 0), (9005, 0), (9007, 0), (9008, 0);
INSERT INTO reports_otp (game_id, user_id, post, swin, gwin, got, sgls, sass, quit, disc, gendphase, shit, sovr, govr, gsav, gso, created_at) VALUES
  (9001, $p1, 4, 1, NULL, NULL, 3, 2, 0, 0, 0, 5, 80, NULL, NULL, NULL, '2026-12-20 12:00'),
  (9002, $p1, 4, 0, NULL, NULL, 0, 1, 0, 0, 0, 0, 60, NULL, NULL, NULL, '2026-12-01 12:00'),
  (9003, $p1, 3, 0, NULL, NULL, 1, 0, 0, 0, 0, 20, 150, NULL, NULL, NULL, '2026-12-20 13:00'),
  (9004, $p1, 0, NULL, 1, 0, NULL, NULL, 0, 0, 0, NULL, NULL, 90, 30, 1, '2026-12-20 14:00'),
  (9005, $p1, 0, NULL, 0, 1, NULL, NULL, 0, 0, 0, NULL, NULL, NULL, 120, 0, '2026-12-20 15:00'),
  (9007, $p1, 4, 1, NULL, NULL, 5, 0, 0, 0, 1, 50, 100, NULL, NULL, NULL, '2026-12-20 16:00'),
  (9008, $p1, 4, 0, NULL, NULL, 5, 0, 1, 0, 0, 50, 100, NULL, NULL, NULL, '2026-12-20 17:00');
"@ | Out-Null
}

$want = @{ 1 = "5 GP 2-1-2 7 PTS"; 2 = "0 GP 0-0-0 0 PTS" }
# Goals and assists apart (the EASHL scorer banner, src/scorer_banner.h): the counted games' sgls / sass.
$wantGA = @{ 1 = "4 G 3 A"; 2 = "0 G 0 A" }
# The player level (EashlStats.Level): level, XP into it / XP it takes, total XP.
$wantLevel = @{ 1 = "LVL 3 235/440 1055 XP"; 2 = "LVL 1 0/400 0 XP" }
if (-not $ServerOnly -and $Lock) {
    if (Split-Path $Lock) { New-Item -ItemType Directory -Force (Split-Path $Lock) | Out-Null }
    $lockEnd = (Get-Date).AddHours(2)
    while ($true) {
        try { New-Item -ItemType File $Lock -ErrorAction Stop | Out-Null; break }
        catch {
            if ((Get-Date) -gt $lockEnd) { throw "lock $Lock held for 2 h (delete it if no rig runs)" }
            Write-Host "[otp-card] waiting for $Lock"; Start-Sleep -Seconds 15
        }
    }
}
Set-Content -Path $summary -Value ("otp_card.ps1{3} at {0:yyyy-MM-dd HH:mm:ss}, exe {1}, game {2}" -f (Get-Date), $Exe, $GameRoot, $(if ($ServerOnly) { " -ServerOnly" } else { "" }))
$ok = $false
$pids = @{}
try {
    StartPg
    Say "postgres on $PgPort"
    foreach ($n in 1..2) { Remove-Item (Join-Path $ol "p$n\*.png"), (LogOf $n) -ErrorAction SilentlyContinue }
    $env:NHL_FPS_CAP = "60"
    $env:NHL_APT_TRACE = "1"
    $env:NHL_FAST_BOOT = "4"
    $env:NHL_LOG_ASSET_OPENS = "1"
    $env:NHL_TEST_LIGHT = "1"
    if ($ServerOnly) {
        # The servers without copies: Count 2 starts them, then the copies are stopped.
        & (Join-Path $PSScriptRoot "online_test.ps1") -Count 2 -BlazeApi -Database $connection -Exe $Exe -GameRoot $GameRoot | Out-Null
        foreach ($p in Get-CimInstance Win32_Process -Filter "Name='nhllegacy.exe'") {
            if ($p.CommandLine -like "*$ol\p*") { Stop-Process -Id $p.ProcessId -Force -ErrorAction SilentlyContinue }
        }
        Until "Blaze's tables" 60 { try { (Sql "SELECT count(*) FROM information_schema.tables WHERE table_name IN ('known_users','reports_otp','games','eashl_games')") -eq "4" } catch { $false } }
        Sql "INSERT INTO known_users (blaze_id, xuid, name, seen) VALUES (1001, 1001, 'Player1', 1), (1002, 1002, 'Player2', 1) ON CONFLICT DO NOTHING" | Out-Null
    } else {
        & (Join-Path $PSScriptRoot "online_test.ps1") -Count 2 -BlazeApi -Database $connection -Exe $Exe -GameRoot $GameRoot | Out-Null
        foreach ($p in Get-CimInstance Win32_Process -Filter "Name='nhllegacy.exe'") {
            foreach ($n in 1..2) { if ($p.CommandLine -like "*online-local\p$n\user*") { $pids[$n] = $p.ProcessId } }
        }
        Say "started"
        $last = @{ 1 = -9; 2 = -9 }
        Until "past the title" 150 {
            foreach ($n in 1..2) {
                if (-not (LogMatch (LogOf $n) "\[db-open\] db\\nhlng\.db")) { Send $n @("A 100"); continue }
                $d = Draws $n
                if ($d -ge 55 -and $d -lt 85 -and $clock.Elapsed.TotalSeconds - $last[$n] -ge 3) { Send $n @("START"); $last[$n] = $clock.Elapsed.TotalSeconds }
            }
            @(1..2 | Where-Object { (Draws $_) -lt 85 }).Count -eq 0
        }
        Until "signed in" 120 { (Blaze "Player1: logged in") -and (Blaze "Player2: logged in") }
        Until "both in known_users" 30 { (Sql "SELECT count(*) FROM known_users WHERE name IN ('Player1','Player2')") -eq "2" }
    }
    $p1 = [long](Sql "SELECT blaze_id FROM known_users WHERE name = 'Player1' ORDER BY seen DESC LIMIT 1")
    Seed $p1
    Say "seeded Player1 ($p1)"
    foreach ($n in 1..2) {
        $j = Get-Json "http://127.0.0.1:8470/api/players/Player$n/otp"
        Verdict "match server answers Player$n's line $($want[$n])" ((LineText $j) -eq $want[$n]) (LineText $j)
        $ga = "$($j.goals) G $($j.assists) A"
        Verdict "match server answers Player$n's goals and assists $($wantGA[$n])" ($ga -eq $wantGA[$n]) $ga
        $lv = "LVL $($j.level) $($j.level_xp)/$($j.level_next) $($j.xp) XP"
        Verdict "match server answers Player$n's level $($wantLevel[$n])" ($lv -eq $wantLevel[$n]) $lv
    }
    $nobody = Get-Json "http://127.0.0.1:8470/api/players/NoSuchPlayer/otp"
    Verdict "an unknown player is a 404" ($nobody.error -like "404*") (LineText $nobody)
    if (-not $ServerOnly) {
        ToRoom 2
        ToRoom 1
        foreach ($n in 1..2) { Send $n @("wait 3000", "shot p_room") }
        Pause 5
        foreach ($n in 1..2) {
            $log = LogFrom $n 0
            $line = [regex]::Match($log, "\[otp-card\] Player$n`: (\d+ GP \S+ \d+ PTS) LVL (\d+)")
            Verdict "Player$n's copy fetched its line $($want[$n])" ($line.Success -and $line.Groups[1].Value -eq $want[$n]) $(if ($line.Success) { $line.Groups[1].Value } else { "none" })
            $answered = @([regex]::Matches($log, "\[otp-card\] slot \d+ attribute (2[1-5]) = (\d+)") | ForEach-Object { "$($_.Groups[1].Value)=$($_.Groups[2].Value)" } | Select-Object -Unique)
            Verdict "Player$n's card read attributes 21-25 from it" (@($answered | ForEach-Object { $_.Split("=")[0] } | Select-Object -Unique).Count -eq 5) ($answered -join " ")
            $wantLvl = $wantLevel[$n].Split(" ")[1]
            Verdict "Player$n's card LVL (attribute 25) is $wantLvl" ($answered -contains "25=$wantLvl") ($answered -join " ")
            Verdict "Player$n's game relabelled the card" ($log -match "\[branding\] online player card labels PTS and LVL|generated files reused") ""
        }
    }
    $ok = $true
} catch {
    Say "stopped: $_"
} finally {
    & (Join-Path $PSScriptRoot "online_test.ps1") -Stop | Out-Null
    foreach ($id in $pids.Values) { Stop-Process -Id $id -Force -ErrorAction SilentlyContinue }
    Start-Sleep -Seconds 2
    StopPg
    if (-not $ServerOnly -and $Lock) { Remove-Item $Lock -ErrorAction SilentlyContinue }
    Copy-Item $blazeLog, (Join-Path $repo "out\online-test\matchserver.log") $Out -ErrorAction SilentlyContinue
    if (-not $ServerOnly) {
        Copy-Item (LogOf 1), (LogOf 2) $Out -ErrorAction SilentlyContinue
        foreach ($n in 1..2) {
            foreach ($png in Get-ChildItem (Join-Path $ol "p$n\p_*.png") -ErrorAction SilentlyContinue) {
                Move-Item $png.FullName (Join-Path $Out ("p$n" + $png.Name.Substring(1))) -Force
            }
        }
    }
}
if (-not $ServerOnly) {
    $shots = @(Get-ChildItem (Join-Path $Out "p[12]_room.png") -ErrorAction SilentlyContinue).Count
    Verdict "room screenshots written" ($shots -eq 2) "$shots of 2"
}
Verdict "run completed" $ok
Add-Content -Path $summary -Value ""
Add-Content -Path $summary -Value $verdicts
Write-Host ($verdicts -join "`n")
