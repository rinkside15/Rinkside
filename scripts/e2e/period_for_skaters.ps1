# Create Game Session (EASHL > Lobby > Team Play Lobby, OTP Club Rules on): Period Length follows a
# change of Skaters by hand (src/online/session_settings.cpp): 3 vs 3 sets 3 MIN, 5 vs 5 sets 5 MIN back,
# and a length picked after that stays. Starts the local servers and two copies
# (scripts\e2e\online_test.ps1 -Otp -Count 2; Player2 only idles) and drives Player1 with the scripted pad
# (src/dev_pad.cpp): Skaters right (3 vs 3), right (5 vs 5), right (3 vs 3), then Period Length right
# (5 MIN), then A: Blaze must get the session with PeriodLength=5 and Skaters=3. The game's own log
# line for each change and a screenshot after each step (01..05) land in <Out>.
#
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\period_for_skaters.ps1 -Out <dir> -GameRoot <game>
#   -Exe <path>      game program, relative to the repo (default: the optimized build)
#   -GameRoot <dir>  game files; its _mods must come from this checkout's tools\content\ui_patch.py
#   -Lock <file>     game window lock (default D:\rinkside-wt\game-run.lock)
# <Out>\summary.txt ends with PASS/FAIL per check.
param(
    [Parameter(Mandatory = $true)][string]$Out,
    [string]$Exe = "out\build\win-amd64-vk-opt\nhllegacy.exe",
    [string]$GameRoot = "",
    [string]$Lock = "D:\rinkside-wt\game-run.lock",
    [int]$Budget = 300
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
    $line = "[period {0,4}s] {1}" -f [int]$clock.Elapsed.TotalSeconds, $s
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
        if ($clock.Elapsed.TotalSeconds -ge $end) { Send 1 @("shot p_99_stuck"); throw "no $what after $max s" }
        Pause 0.5
    }
    Say $what
}
function Go([string]$what, [int[]]$who, [string[]]$press, [string]$until, [int]$max = 30) {
    $from = @{}
    foreach ($n in $who) { $from[$n] = LogSize $n; Send $n $press }
    Until $what $max { @($who | Where-Object { (LogFrom $_ $from[$_]) -notmatch $until }).Count -eq 0 }
}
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
# One press on the settings list, then a screenshot; the log written meanwhile is returned.
function Step([string]$button, [string]$shot = "") {
    $from = LogSize 1
    Send 1 $(if ($shot) { @($button, "wait 800", "shot p_$shot") } else { @($button) })
    Pause 2
    LogFrom 1 $from
}

if ($Lock) {
    # Its folder first (otherwise every attempt fails as if held), and a deadline: a rig that
    # crashed leaves the file behind.
    if (Split-Path $Lock) { New-Item -ItemType Directory -Force (Split-Path $Lock) | Out-Null }
    $lockEnd = (Get-Date).AddHours(2)
    while ($true) {
        try { New-Item -ItemType File $Lock -ErrorAction Stop | Out-Null; break }
        catch {
            if ((Get-Date) -gt $lockEnd) { throw "lock $Lock held for 2 h (delete it if no rig runs)" }
            Write-Host "[period] waiting for $Lock"; Start-Sleep -Seconds 15
        }
    }
}
Set-Content -Path $summary -Value ("period_for_skaters.ps1 at {0:yyyy-MM-dd HH:mm:ss}, exe {1}, game {2}" -f (Get-Date), $Exe, $GameRoot)
$ok = $false
$pids = @{}
try {
    foreach ($n in 1..2) { Remove-Item (Join-Path $ol "p$n\*.png"), (LogOf $n) -ErrorAction SilentlyContinue }
    $env:NHL_FPS_CAP = "60"
    $env:NHL_APT_TRACE = "1"
    $env:NHL_FAST_BOOT = "4"
    $env:NHL_LOG_ASSET_OPENS = "1"
    $env:NHL_TEST_LIGHT = "1"
    Remove-Item Env:NHL_TEST_SKATERS -ErrorAction SilentlyContinue   # Skaters by hand only
    & (Join-Path $PSScriptRoot "online_test.ps1") -Otp -Count 2 -Exe $Exe -GameRoot $GameRoot | Out-Null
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
    Until "signed in" 120 { Blaze "Player1: logged in" }
    Until "at the welcome" 30 { (LogFrom 1 0) -match "\[asset-open\] \S*\\welcomebackscreen\.big[\s\S]*onAnimateInComplete" }
    Go "in the main menu" 1 @("A") "Flow menu change: true"
    Press 1 "DOWN" "mainMenuItems::handleEvent"
    Pause 1
    Press 1 "DOWN" "mainMenuItems::handleEvent"
    Go "the room list" 1 @("wait 500", "A") "\[asset-open\] \S*\\roomlistscreen\.big[\s\S]*onAnimateInComplete"
    Go "in the room" 1 @("wait 1500", "A") "\[asset-open\] \S*\\lobby\\room\.big[\s\S]*onAnimateInComplete"
    Go "the create session screen" 1 @("X") "\[asset-open\] \S*\\createsessionscreen\.big[\s\S]*onAnimateInComplete"
    Pause 1
    # Rows: Game Type, Game Mode, Max Number of Players, Max DNF%, Private Session, OTP Club Rules,
    # Skaters, Period Length.
    foreach ($i in 1..6) { $null = Step "DOWN" }
    $null = Step "wait 10" "01_skaters_5"
    $log = Step "RIGHT" "02_skaters_3"
    Verdict "Skaters 3 vs 3 by hand sets Period Length 3 MIN" ($log -match "Skaters 3, Period Length 3 minutes")
    $log = Step "RIGHT" "03_skaters_5"
    Verdict "Skaters 5 vs 5 by hand sets Period Length 5 MIN" ($log -match "Skaters 5, Period Length 5 minutes")
    $log = Step "RIGHT" "04_skaters_3_again"
    Verdict "Skaters 3 vs 3 again sets Period Length 3 MIN" ($log -match "Skaters 3, Period Length 3 minutes")
    $null = Step "DOWN"
    $log = Step "RIGHT" "05_period_by_hand"
    Verdict "a Period Length picked by hand is left alone" ($log -notmatch "Period Length \d+ minutes")
    Send 1 @("A")
    Until "session created" 30 { Blaze "Player1: (createGame|resetDedicatedServer)" }
    $m = LogMatch $blazeLog "Player1: (createGame|resetDedicatedServer).*attribs (.*)" -Last
    $attribs = if ($m) { $m.Groups[2].Value } else { "" }
    Verdict "the session Blaze gets is 3 on 3 with the period picked by hand (5)" ($attribs -match "PeriodLength=5\b" -and $attribs -match "Skaters=3\b") $attribs
    $ok = $true
} catch {
    Say "stopped: $_"
} finally {
    & (Join-Path $PSScriptRoot "online_test.ps1") -Stop | Out-Null
    foreach ($id in $pids.Values) { Stop-Process -Id $id -Force -ErrorAction SilentlyContinue }
    Start-Sleep -Seconds 2
    if ($Lock) { Remove-Item $Lock -ErrorAction SilentlyContinue }
    Copy-Item (LogOf 1), $blazeLog $Out -ErrorAction SilentlyContinue
    foreach ($png in Get-ChildItem (Join-Path $ol "p1\p_*.png") -ErrorAction SilentlyContinue) {
        Move-Item $png.FullName (Join-Path $Out ("p1" + $png.Name.Substring(1))) -Force
    }
}
Verdict "run completed" $ok
Add-Content -Path $summary -Value ""
Add-Content -Path $summary -Value $verdicts
Write-Host ($verdicts -join "`n")
