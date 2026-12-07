# E2E: a profile with its own roster save goes online and back to the main menu (the online roster swap and
# RinkSide's restore of the player's roster, src/online/online.cpp UseOnlineRoster / RestorePlayerRoster), then
# tours the menus. Crash reports of 0.29.1 (13, three players): "Call to invalid or unregistered function at guest
# address 0x00000000" in the front end after "roster: main menu -> the player's own roster again".
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\roster_restore_menus.ps1 -Out <dir> -Save <roster save> [-GameRoot <game>]
#   -Exe <path>   game program, relative to the repo (default: the dev build)
#   -Save <file>  the roster save Player1's profile loads at sign-in (Xbox RosterFile or SYS-DATA); Player1 needs a
#                 profile from an earlier online rig run (out\online-local\p1\user)
# Writes <Out>\summary.txt (verdicts, RESULT PASS/FAIL), the copies' logs and r_*.png shots.
param(
    [Parameter(Mandatory = $true)][string]$Out,
    [Parameter(Mandatory = $true)][string]$Save,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [string]$GameRoot = "",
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
    $line = "[roster-menus {0,4}s] {1}" -f [int]$clock.Elapsed.TotalSeconds, $s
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
        if ($clock.Elapsed.TotalSeconds -ge $end) { Send 1 @("shot r_99_stuck"); Pause 2; throw "no $what after $max s" }
        Pause 0.5
    }
    Say $what
}
function Go([string]$what, [int[]]$who, [string[]]$press, [string]$until, [int]$max = 30) {
    $from = @{}
    foreach ($n in $who) { $from[$n] = LogSize $n; Send $n $press }
    Until $what $max { @($who | Where-Object { (LogFrom $_ $from[$_]) -notmatch $until }).Count -eq 0 }
}
function Fatal {
    foreach ($n in 1..2) {
        $m = [regex]::Match((LogFrom $n 0), "\[FATAL\][^\r\n]*")
        if ($m.Success) { return "Player$($n): $($m.Value)" }
    }
    ""
}

Set-Content -Path $summary -Value ("roster_restore_menus.ps1 at {0:yyyy-MM-dd HH:mm:ss}, exe {1}, game {2}, save {3}" -f (Get-Date), $Exe, $GameRoot, $Save)
$ok = $false
try {
    foreach ($n in 1..2) { Remove-Item (Join-Path $ol "p$n\r_*.png"), (LogOf $n) -ErrorAction SilentlyContinue }
    # Player1's profile loads its newest roster save at sign-in.
    & py -3 -I (Join-Path $repo "tools\content\roster_xbox.py") install $Save (Join-Path $ol "p1\user") --name RestoreTest | Out-Null
    if ($LASTEXITCODE) { throw "roster_xbox.py install failed (run an online rig once so Player1 has a profile)" }
    Say "roster save installed for Player1"
    $env:NHL_FPS_CAP = "60"
    $env:NHL_APT_TRACE = "1"
    $env:NHL_FAST_BOOT = "4"
    $env:NHL_LOG_ASSET_OPENS = "1"
    $env:NHL_TEST_LIGHT = "1"
    & (Join-Path $PSScriptRoot "online_test.ps1") -Count 2 -Tunnel -Exe $Exe -GameRoot $GameRoot | Out-Null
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
    Verdict "Player1 signed in with its roster save" ((LogFrom 1 0) -match "\[roster\] a roster save loaded")
    # Online Versus Play: the online roster check swaps in the online roster; back out to the main menu.
    $toVersus = @("wait 3000", "A 150", "wait 2500", "DOWN 150", "wait 1500", "DOWN 150", "wait 1500", "DOWN 150", "wait 1500",
                  "A 150", "wait 2500", "DOWN 150", "wait 1500", "A 150")
    Go "Online Versus Play: Player1" 1 $toVersus "\[asset-open\] \S*\\matchmakingscreen\.big[\s\S]*onAnimateInComplete" 50
    # Play a Friend makes a session (its roster check swaps in the online roster), then leave it (B, Yes).
    $s1 = LogSize 1
    Send 1 @("wait 1500", "RIGHT 300", "wait 3000")
    Pause 5
    $team = "\[asset-open\] \S*\\versus\\nhlteamselectscreen\.big[\s\S]*onAnimateInComplete"
    for ($try = 1; (LogFrom 1 $s1) -notmatch $team; $try++) {
        if ($try -gt 6) { throw "Play a Friend never opened team select" }
        Send 1 @("A 400"); Pause 8
    }
    Say "Player1 in a Play a Friend session"
    Pause 3
    Verdict "the online roster swap ran" ((LogFrom 1 0) -match "\[online\] roster: \S+ -> online roster")
    $m = LogSize 1
    for ($i = 1; $i -le 8 -and (LogFrom 1 $m) -notmatch "main menu -> the player's own roster again"; $i++) {
        Send 1 @("B 300", "wait 2500", "UP 300", "wait 600", "A 300"); Pause 6
    }
    Verdict "the player's roster came back at the main menu" ((LogFrom 1 $m) -match "main menu -> the player's own roster again")
    Send 1 @("wait 1500", "shot r_01_main")
    # The tour: idle, Play > Play Now team select and back, Play > Career > Be a GM > New and back, Season and back.
    $tour = @(
        @("idle 20 s", @("wait 20000")),
        @("Play Now team select", @("A 300", "wait 2500", "A 300", "wait 6000", "shot r_02_playnow", "B 300", "wait 2500", "B 300", "wait 2500")),
        @("Be a GM", @("A 300", "wait 2500", "DOWN 300", "wait 900", "DOWN 300", "wait 900", "DOWN 300", "wait 900", "DOWN 300", "wait 900",
                        "A 300", "wait 2500", "DOWN 300", "wait 900", "A 300", "wait 3000", "A 300", "wait 8000", "shot r_03_bagm",
                        "B 300", "wait 3000", "B 300", "wait 2500", "B 300", "wait 2500", "B 300", "wait 2500")),
        @("Season", @("A 300", "wait 2500", "DOWN 300", "wait 900", "DOWN 300", "wait 900", "DOWN 300", "wait 900", "DOWN 300", "wait 900",
                       "A 300", "wait 2500", "DOWN 300", "wait 900", "DOWN 300", "wait 900", "A 300", "wait 3000", "A 300", "wait 8000",
                       "shot r_04_season", "B 300", "wait 3000", "B 300", "wait 2500", "B 300", "wait 2500", "B 300", "wait 2500")),
        @("idle 60 s", @("wait 60000", "shot r_05_end"))
    )
    foreach ($step in $tour) {
        Send 1 $step[1]
        $ms = ($step[1] | Where-Object { $_ -match "^wait (\d+)" } | ForEach-Object { [int]($_ -replace "\D", "") } | Measure-Object -Sum).Sum
        Pause ([math]::Ceiling($ms / 1000) + 4)
        $f = Fatal
        Say ("tour: {0}{1}" -f $step[0], $(if ($f) { " -> CRASH $f" } else { "" }))
        if ($f) { break }
    }
    $f = Fatal
    Verdict "no guest crash after the restore and the menu tour" (-not $f) $f
    $ok = $true
}
catch {
    Say "stopped: $($_.Exception.Message)"
}
finally {
    Pause 1 -ErrorAction SilentlyContinue
    foreach ($n in 1..2) { Get-ChildItem (Join-Path $ol "p$n") -Filter "r_*.png" -ErrorAction SilentlyContinue | ForEach-Object { Copy-Item $_.FullName (Join-Path $Out ("p{0}_{1}" -f $n, $_.Name)) -Force } }
    foreach ($n in 1..2) { Copy-Item (LogOf $n) (Join-Path $Out "p$n.log") -Force -ErrorAction SilentlyContinue }
    & (Join-Path $PSScriptRoot "online_test.ps1") -Stop | Out-Null
    Say "stopped the stack"
    foreach ($v in $verdicts) { Say $v }
    $all = $verdicts.Count -gt 0 -and @($verdicts | Where-Object { $_ -like "FAIL*" }).Count -eq 0
    Say ("RESULT {0}" -f $(if ($all -and $ok) { "PASS" } else { "FAIL" }))
}
