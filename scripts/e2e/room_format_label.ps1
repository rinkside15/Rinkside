# A lobby room's member list: a member in a Team Play game shows its format, 3v3 or 5v5, beside the
# controller icon (tools/content/ui_patch.py ROOM, the Blaze server's "band" game attribute in
# GameManager.ListedAttributes). Starts the local servers and two copies (scripts\e2e\online_test.ps1 -Otp
# -Count 2) and drives both with the scripted pad (src/dev_pad.cpp): both go to EASHL > Lobby > Team
# Play Lobby; Player1 makes a session there (Skaters as -Skaters asks) and Player2, who stays in the
# room, takes screenshots of its member list (p2_01..p2_03). Blaze must list the session with
# band=<n>v<n>; the screenshots are the visible check.
#
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\room_format_label.ps1 -Out <dir> -GameRoot <game>
#   -Exe <path>      game program, relative to the repo (default: the optimized build)
#   -GameRoot <dir>  game files; its _mods must come from this checkout's tools\content\ui_patch.py
#   -Skaters 3|5     the session Player1 makes (default 3)
#   -Lock <file>     game window lock (default D:\rinkside-wt\game-run.lock)
# <Out>\summary.txt ends with PASS/FAIL per check.
param(
    [Parameter(Mandatory = $true)][string]$Out,
    [string]$Exe = "out\build\win-amd64-vk-opt\nhllegacy.exe",
    [string]$GameRoot = "",
    [ValidateSet("3", "5")][string]$Skaters = "3",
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
    $line = "[room-format {0,4}s] {1}" -f [int]$clock.Elapsed.TotalSeconds, $s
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
        if ($clock.Elapsed.TotalSeconds -ge $end) { foreach ($n in 1..2) { Send $n @("shot p_99_stuck") }; throw "no $what after $max s" }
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

if ($Lock) {
    # Its folder first (otherwise every attempt fails as if held), and a deadline: a rig that
    # crashed leaves the file behind.
    if (Split-Path $Lock) { New-Item -ItemType Directory -Force (Split-Path $Lock) | Out-Null }
    $lockEnd = (Get-Date).AddHours(2)
    while ($true) {
        try { New-Item -ItemType File $Lock -ErrorAction Stop | Out-Null; break }
        catch {
            if ((Get-Date) -gt $lockEnd) { throw "lock $Lock held for 2 h (delete it if no rig runs)" }
            Write-Host "[room-format] waiting for $Lock"; Start-Sleep -Seconds 15
        }
    }
}
Set-Content -Path $summary -Value ("room_format_label.ps1 -Skaters {3} at {0:yyyy-MM-dd HH:mm:ss}, exe {1}, game {2}" -f (Get-Date), $Exe, $GameRoot, $Skaters)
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
    Until "signed in" 120 { (Blaze "Player1: logged in") -and (Blaze "Player2: logged in") }
    ToRoom 2
    ToRoom 1
    Send 2 @("wait 1500", "shot p_00_room_before")
    Go "Player1's create session screen" 1 @("X") "\[asset-open\] \S*\\createsessionscreen\.big[\s\S]*onAnimateInComplete"
    Pause 1
    # Rows: Game Type, Game Mode, Max Number of Players, Max DNF%, Private Session, OTP Club Rules, Skaters.
    foreach ($i in 1..6) { Send 1 @("DOWN"); Pause 0.6 }
    if ($Skaters -eq "3") { Send 1 @("RIGHT"); Pause 1 }
    Send 1 @("wait 500", "shot p_01_settings", "A")
    Until "session created" 30 { Blaze "Player1: (createGame|resetDedicatedServer)" }
    $m = LogMatch $blazeLog "Player1: (createGame|resetDedicatedServer).*attribs (.*)" -Last
    $attribs = if ($m) { $m.Groups[2].Value } else { "" }
    $want = if ($Skaters -eq "3") { "Skaters=3\b" } else { "^(?![\s\S]*Skaters=3\b)" }
    Verdict "the session Blaze gets is $Skaters on $Skaters" ($attribs -match $want) $attribs
    # The room's member list refreshes from the game list and the members' session data.
    foreach ($i in 1..3) { Pause 5; Send 2 @("shot p_0${i}_room") }
    Pause 3
    $ok = $true
} catch {
    Say "stopped: $_"
} finally {
    & (Join-Path $PSScriptRoot "online_test.ps1") -Stop | Out-Null
    foreach ($id in $pids.Values) { Stop-Process -Id $id -Force -ErrorAction SilentlyContinue }
    Start-Sleep -Seconds 2
    if ($Lock) { Remove-Item $Lock -ErrorAction SilentlyContinue }
    Copy-Item (LogOf 1), (LogOf 2), $blazeLog $Out -ErrorAction SilentlyContinue
    foreach ($n in 1..2) {
        foreach ($png in Get-ChildItem (Join-Path $ol "p$n\p_*.png") -ErrorAction SilentlyContinue) {
            Move-Item $png.FullName (Join-Path $Out ("p$n" + $png.Name.Substring(1))) -Force
        }
    }
}
$shots = @(Get-ChildItem (Join-Path $Out "p2_0[1-3]_room.png") -ErrorAction SilentlyContinue).Count
Verdict "Player2's room screenshots written" ($shots -eq 3) "$shots of 3"
Verdict "run completed" $ok
Add-Content -Path $summary -Value ""
Add-Content -Path $summary -Value $verdicts
Write-Host ($verdicts -join "`n")
