# E2E: two friends on one team against the CPU in an Online Versus Play a Friend game.
# A fresh local stack (scripts\e2e\online_test.ps1 -Tunnel, two light copies, Player1 and Player2 friends), both to
# Online Versus Play; Player1 makes a Play a Friend game and invites Player2, who accepts and joins Away; at
# Select Teams Player2 presses RIGHT to join Player1 at Home (src/coop_versus_assets.inc); the match must start with
# both in one team's lineup and the other team the CPU's, on both copies, and play a minute without a desync.
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\coop_friend_versus.ps1 -Out <dir> -GameRoot <game>
#   -Exe <path>       game program, relative to the repo (default: the dev build)
#   -OneVsOne         nobody changes sides: the game must be Play a Friend as before (one friend a side)
#   -GameServer       the stack has a game server provider (online_test.ps1 -Otp): the game must play on it
#                     (CLIENT_SERVER_DEDICATED). Without it Blaze finds no server and the creator hosts
#                     (the fallback: CLIENT_SERVER_PEER_HOSTED, "no game server instance" in Blaze's log)
#   -Probe "a,b,..."  from Online Versus Play, press these on Player1 one at a time with a shot after each, then stop
#   -Budget <s>       give up after this long (default 900)
# Writes <Out>\summary.txt (verdicts, RESULT PASS/FAIL), the copies' logs and c_*.png shots.
param(
    [Parameter(Mandatory = $true)][string]$Out,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [string]$GameRoot = "",
    [switch]$OneVsOne,
    [switch]$GameServer,
    [string]$Probe = "",
    [int]$Budget = 900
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
    $line = "[coop-versus {0,4}s] {1}" -f [int]$clock.Elapsed.TotalSeconds, $s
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
function Shots([string]$name) { foreach ($n in 1..2) { Send $n @("shot c_$name") } }

Set-Content -Path $summary -Value ("coop_friend_versus.ps1 at {0:yyyy-MM-dd HH:mm:ss}, exe {1}, game {2}" -f (Get-Date), $Exe, $GameRoot)
$ok = $false
try {
    foreach ($n in 1..2) { Remove-Item (Join-Path $ol "p$n\*.png"), (LogOf $n) -ErrorAction SilentlyContinue }
    $env:NHL_FPS_CAP = "60"
    $env:NHL_APT_TRACE = "1"
    $env:NHL_FAST_BOOT = "4"
    $env:NHL_LOG_ASSET_OPENS = "1"
    $env:NHL_TEST_LIGHT = "1"
    & (Join-Path $PSScriptRoot "online_test.ps1") -Count 2 -Tunnel -Otp:$GameServer -Exe $Exe -GameRoot $GameRoot | Out-Null
    Say "started"
    $api = "http://127.0.0.1:8470"
    Until "match server up" 60 { try { $null = Invoke-RestMethod "$api/api/online" -TimeoutSec 2; $true } catch { $false } }
    foreach ($pair in @(@("Player1", "Player2"), @("Player2", "Player1"))) {
        $token = (Invoke-RestMethod "$api/api/login" -Method Post -ContentType "application/json" -Body (@{ username = $pair[0]; password = "online-test" } | ConvertTo-Json)).token
        $r = Invoke-RestMethod "$api/api/friends" -Method Post -Headers @{ Authorization = "Bearer $token" } -ContentType "application/json" -Body (@{ username = $pair[1] } | ConvertTo-Json)
        Say "$($pair[0]) befriends $($pair[1]): $($r.status)"
    }
    $last = @{ 1 = -9; 2 = -9 }
    Until "past the title" 150 {
        foreach ($n in 1..2) {
            if (-not (LogMatch (LogOf $n) "\[db-open\] db\\nhlng\.db")) { Send $n @("A 100"); continue }
            $d = Draws $n
            if ($d -ge 55 -and $d -lt 85 -and $clock.Elapsed.TotalSeconds - $last[$n] -ge 3) { Send $n @("START"); $last[$n] = $clock.Elapsed.TotalSeconds }
        }
        @(1..2 | Where-Object { (Draws $_) -lt 85 }).Count -eq 0
    }
    $firstRun = @{ 1 = -9; 2 = -9 }
    Until "both signed in" 120 {
        foreach ($n in 1..2) {
            if ((Blaze "Player$($n): logged in") -or -not (LogMatch (LogOf $n) "selectexperience\.big")) { continue }
            if ($clock.Elapsed.TotalSeconds - $firstRun[$n] -ge 3) { Send $n @("A"); $firstRun[$n] = $clock.Elapsed.TotalSeconds }
        }
        @(1..2 | Where-Object { -not (Blaze "Player$($_): logged in") }).Count -eq 0
    }
    Until "both at the welcome" 30 { @(1..2 | Where-Object { (LogFrom $_ 0) -notmatch "\[asset-open\] \S*\\welcomebackscreen\.big[\s\S]*onAnimateInComplete" }).Count -eq 0 }
    Go "both in the main menu" 1, 2 @("A") "Flow menu change: true"
    # Play > Online (3 down) > Online Versus Play (1 down)
    $toVersus = @("wait 3000", "A 150", "wait 2500", "DOWN 150", "wait 1500", "DOWN 150", "wait 1500", "DOWN 150", "wait 1500",
                  "A 150", "wait 2500", "DOWN 150", "wait 1500", "A 150")
    Go "Online Versus Play: Player1" 1 $toVersus "\[asset-open\] \S*\\matchmakingscreen\.big[\s\S]*onAnimateInComplete" 50
    if ($Probe) {
        Send 1 @("wait 1500", "shot c_00_versus")
        $i = 0
        foreach ($b in $Probe -split ",") { $i++; Send 1 @($b, "wait 3500", ("shot c_00_{0:D2}_{1}" -f $i, ($b -replace '[ :]', '_'))) }
        Pause (6 + 4 * @($Probe -split ",").Count)
        throw "probed ($Probe)"
    }
    # Play a Friend (the tile right of Ranked Quick Match), Invite to Game (A) makes the session and opens team
    # select; there the left stick opens RinkSide's friends list.
    $f1 = LogSize 1; $f2 = LogSize 2
    $team = "\[asset-open\] \S*\\versus\\nhlteamselectscreen\.big[\s\S]*onAnimateInComplete"
    Send 1 @("wait 1500", "RIGHT 300", "wait 3000", "shot c_01_paf")
    Pause 5
    for ($try = 1; (LogFrom 1 $f1) -notmatch $team; $try++) {
        if ($try -gt 6) { Shots "99_stuck"; Pause 2; throw "Play a Friend never opened team select" }
        Send 1 @("A 400"); Pause 8
    }
    Say "Player1 at team select (Play a Friend session)"
    Pause 3
    Send 1 @("shot c_01b_team_select", "LS 300")
    Until "Player1's invite list" 15 { (LogFrom 1 $f1) -match "\[online\] invite friends" }
    Pause 3
    Send 1 @("shot c_02_list", "A 300")
    Until "invite delivered" 20 { (LogFrom 1 $f1) -match "\[online\] invite to [0-9A-F]+: delivered" }
    Send 1 @("wait 1000", "B")
    Until "Player2 got the invite" 20 { (LogFrom 2 $f2) -match "\[online\] Player1 invited you" }
    Send 2 @("shot c_03_invite", "accept")
    Until "Player2 at team select" 90 { (LogFrom 2 $f2) -match $team }
    Pause 4
    Shots "04_team_select"
    # Player2 joined Away; RIGHT asks for the Home group (Player1's). -OneVsOne leaves the sides as they are.
    if (-not $OneVsOne) {
        $m1 = LogSize 1
        Send 2 @("RIGHT 300", "wait 4000", "shot c_04b_switched")
        Until "Player2's switch arbitrated" 20 { (LogFrom 1 $m1) -match "ArbitrateGroupForUserChangeRequest:\s+user = Player2" }
        Pause 3
        # The host is in the Home group (its index is the one its own join was given).
        $hostGroup = [regex]::Match((LogFrom 1 0), "GROUP_FOR_PLAYER_CHANGED, data = _GI=(\d);USER_NAME=Player1").Groups[1].Value
        $moves = [regex]::Matches((LogFrom 1 $m1), "GROUP_FOR_PLAYER_CHANGED, data = _GI=(\d);USER_NAME=Player2")
        $now = if ($moves.Count) { $moves[$moves.Count - 1].Groups[1].Value } else { "" }
        Verdict "Player2 joined Player1's side (group $hostGroup)" ($hostGroup -ne "" -and $now -eq $hostGroup) "Player2 in group '$now'"
        foreach ($n in 1..2) { Verdict "Player$($n)'s game allows co-op (native flag)" ((LogFrom $n 0) -match "\[coop-versus\] Play a Friend: both friends may take one side") }
        Shots "04c_sides"
    }
    # Advance (A) on both through team select, jerseys and lineups, a shot after each press.
    $s1 = LogSize 1
    for ($i = 1; $i -le 8; $i++) {
        # the host first: its Advance must not start the match without the friend (co-op lineup ready)
        Send 1 @("A 400"); Pause 3; Send 2 @("A 400")
        Pause 7
        Shots ("05_advance_{0:D2}" -f $i)
        if ((LogFrom 1 $s1) -match "loadingscreenhub\.big") { Say "loading the match"; break }
    }
    # Skip the intro (A now and then) until both copies log the first faceoff's lineup.
    $face = "\[lineup\] first faceoff team (\d): (.*)"
    Until "both at the first faceoff" 300 {
        foreach ($n in 1..2) { if ((LogFrom $n $s1) -notmatch "\[lineup\] first faceoff") { Send $n @("A 200") } }
        Start-Sleep -Seconds 6
        @(1..2 | Where-Object { (LogFrom $_ 0) -notmatch "\[lineup\] first faceoff" }).Count -eq 0
    }
    foreach ($n in 1..2) {
        $lines = (LogFrom $n 0) -split "`n" | Where-Object { $_ -match "\[lineup\] first faceoff team \d: " } | Select-Object -Last 2
        foreach ($l in $lines) { Say ("Player{0}: {1}" -f $n, ($l -replace '^.*\[lineup\] ', '')) }
        $t0 = ($lines | Where-Object { $_ -match "team 0:" }) -join ""
        $t1 = ($lines | Where-Object { $_ -match "team 1:" }) -join ""
        if ($OneVsOne) {
            Verdict "Player$($n)'s game: one friend a side" (($t0 -match "Player1" -and $t1 -match "Player2") -or ($t0 -match "Player2" -and $t1 -match "Player1"))
        } else {
            Verdict "Player$($n)'s game: both friends on one team" (($t0 -match "Player1" -and $t0 -match "Player2") -or ($t1 -match "Player1" -and $t1 -match "Player2"))
            Verdict "Player$($n)'s game: the other team is the CPU's" (($t0 -match "no humans") -or ($t1 -match "no humans"))
        }
    }
    Shots "06_faceoff"
    # Play: both skate (left stick) and shoot for a while.
    $p1 = LogSize 1; $p2 = LogSize 2
    for ($i = 1; $i -le 6; $i++) {
        Send 1 @("LY 30000 2500", "RT 800", "LX -30000 2000", "X 200")
        Send 2 @("LY -30000 2500", "RT 800", "LX 30000 2000", "X 200")
        Pause 10
    }
    Shots "07_play"
    $bad = "desync|connection lost|out of sync|EVENT_PREGAME_SESSION_ENDED|Opponent has left"
    foreach ($n in 1..2) {
        $after = LogFrom $n $(if ($n -eq 1) { $p1 } else { $p2 })
        $hit = ($after -split "`n" | Where-Object { $_ -match $bad -and $_ -notmatch "desync-trace\] (full|sent)" } | Select-Object -First 1)
        Verdict "Player$($n) played 60 s with no desync or lost connection" (-not $hit) $hit
    }
    Pause 20
    Shots "08_play_b"
    $ok = $true
}
catch {
    Say "stopped: $($_.Exception.Message)"
}
finally {
    Pause 1 -ErrorAction SilentlyContinue
    foreach ($n in 1..2) { Get-ChildItem (Join-Path $ol "p$n") -Filter "c_*.png" -ErrorAction SilentlyContinue | ForEach-Object { Copy-Item $_.FullName (Join-Path $Out ("p{0}_{1}" -f $n, $_.Name)) -Force } }
    foreach ($n in 1..2) { Copy-Item (LogOf $n) (Join-Path $Out "p$n.log") -Force -ErrorAction SilentlyContinue }
    & (Join-Path $PSScriptRoot "online_test.ps1") -Stop | Out-Null
    Say "stopped the stack"
    if (Test-Path $blazeLog) {
        Copy-Item $blazeLog (Join-Path $Out "blaze.log") -Force
        # Every online mode asks for a game server (Blaze VersusOnGameServer); with none, the creator hosts.
        $want = if ($GameServer) { "CLIENT_SERVER_DEDICATED" } else { "CLIENT_SERVER_PEER_HOSTED" }
        # C# logs the game's NTOP, the Rust server one ServerGame line per game (otp_match.ps1 GameTopology).
        $m = Select-String -Path $blazeLog -Pattern "mNetworkTopology\(NTOP\) = (CLIENT_SERVER_\w+)|\[ServerGame\]\[INFO\]: game \d+: (Dedicated on|peer hosted|.* peer hosted)" | Select-Object -First 1
        $got = if (-not $m) { "" } elseif ($m.Matches[0].Groups[1].Success) { $m.Matches[0].Groups[1].Value } elseif ($m.Matches[0].Groups[2].Value -eq "Dedicated on") { "CLIENT_SERVER_DEDICATED" } else { "CLIENT_SERVER_PEER_HOSTED" }
        if ($got -or $ok) { Verdict "the game's topology is $want" ($got -eq $want) $(if ($got) { $got } else { "no topology line" }) }
    }
    foreach ($v in $verdicts) { Say $v }
    $all = $verdicts.Count -gt 0 -and @($verdicts | Where-Object { $_ -like "FAIL*" }).Count -eq 0
    Say ("RESULT {0}" -f $(if ($all -and $ok) { "PASS" } else { "FAIL" }))
}
if (-not ($all -and $ok)) { exit 1 }
