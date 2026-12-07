# Self-test of scripts/e2e/rig/Rig.psm1 (no game, no GPU, no network): stand-in "copies" are
# powershell child processes that write a log the way the game does, plus hand-made crash
# files and lock files. Each case below is one failure mode from the module's header list;
# a case prints "ok <name>" or "FAIL <name>: <why>", and the script ends with "all passed"
# (exit 0) or the number of failures (exit 1).
#
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\rig\test_rig.ps1 [-Keep]
#
# -Keep leaves the scratch folder (%TEMP%\rig-selftest-<pid>) for a look at the summary.txt /
# result.json files the cases wrote.
param([switch]$Keep)
$ErrorActionPreference = "Stop"
$root = Join-Path ([IO.Path]::GetTempPath()) "rig-selftest-$PID"
New-Item -ItemType Directory -Force $root | Out-Null
$failures = 0
$ps = (Get-Process -Id $PID).Path   # the same powershell.exe / pwsh runs the stand-ins

function Case([string]$name, [scriptblock]$body) {
    $dir = Join-Path $root ($name -replace '[^\w]+', '_')
    New-Item -ItemType Directory -Force $dir | Out-Null
    try {
        Import-Module (Join-Path $PSScriptRoot "Rig.psm1") -Force -DisableNameChecking
        $why = & $body $dir
        if ($why) { $script:failures++; Write-Host "FAIL $name`: $why" } else { Write-Host "ok $name" }
    } catch {
        $script:failures++; Write-Host "FAIL $name`: threw $($_.Exception.Message)"
    } finally {
        Remove-Module Rig -ErrorAction SilentlyContinue
    }
}
# A stand-in copy: appends "tick N" to $log every $everyMs ms (opened for append and closed each
# time, as the game's logger shares the file), then runs $then (powershell text) and keeps going.
function StandIn([string]$log, [int]$everyMs = 200, [string]$then = "", [int]$afterTicks = 0) {
    $code = @"
`$n = 0
while (`$true) {
    `$n++
    [IO.File]::AppendAllText('$log', "[info] tick `$n`r`n")
    if (`$n -eq $afterTicks) { $then }
    Start-Sleep -Milliseconds $everyMs
}
"@
    Run-Hidden $code
}
# Starts powershell text in a hidden child. -EncodedCommand: a multi-line script with quotes does
# not survive -Command on a Windows command line (the child exits at once with code 1).
function Run-Hidden([string]$code) {
    $enc = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($code))
    Start-Process $ps -ArgumentList "-NoProfile", "-EncodedCommand", $enc -PassThru -WindowStyle Hidden
}
function Json([string]$dir) { Get-Content -Raw (Join-Path $dir "result.json") | ConvertFrom-Json }
function Stop([object[]]$procs) { foreach ($p in $procs) { if ($p -and -not $p.HasExited) { $p.Kill() } } }

# 1. A clean run: PASS, exit code 0, summary.txt and result.json agree.
Case "clean run passes" {
    param($d)
    $log = Join-Path $d "p1.log"
    $p = StandIn $log
    try {
        Start-Rig -Name selftest -Out $d -Lock "" -CrashDir (Join-Path $d "crash") -Budget 60
        Add-RigCopy -Name Player1 -Log $log -Process $p
        Until "three ticks" 10 { [bool](LogMatch $log "tick 3") }
        Verdict "saw three ticks" $true
        $code = Complete-Rig
    } finally { Stop $p }
    $j = Json $d
    if ($code -ne 0) { return "exit code $code" }
    if ($j.result -ne "PASS") { return "result.json says $($j.result)" }
    if (-not ($j.checks | Where-Object { $_.name -eq "run completed" -and $_.pass })) { return "no 'run completed' check" }
    if ((Get-Content (Join-Path $d "summary.txt")) -notcontains "PASS saw three ticks") { return "summary.txt lacks the verdict" }
}

# 2. A failed check: FAIL, exit code 1, the run itself still completed.
Case "failed check fails the run" {
    param($d)
    Start-Rig -Name selftest -Out $d -Lock "" -CrashDir (Join-Path $d "crash")
    Verdict "something" $false "it was wrong"
    $code = Complete-Rig
    $j = Json $d
    if ($code -ne 1) { return "exit code $code" }
    if ($j.result -ne "FAIL") { return "result $($j.result)" }
    if (($j.checks | Where-Object { $_.name -eq "something" }).detail -ne "it was wrong") { return "detail lost" }
}

# 3. A copy's process exits mid-wait: Until stops at once (not at its timeout) and names the copy.
Case "copy exit stops the wait" {
    param($d)
    $log = Join-Path $d "p2.log"
    $p = StandIn $log -then "exit 3" -afterTicks 3
    $t = [Diagnostics.Stopwatch]::StartNew()
    $msg = ""
    try {
        Start-Rig -Name selftest -Out $d -Lock "" -CrashDir (Join-Path $d "crash")
        Add-RigCopy -Name Player2 -Log $log -Process $p
        try { Until "something that never comes" 30 { $false } } catch { $msg = $_.Exception.Message }
        $code = Complete-Rig -Failure $msg
    } finally { Stop $p }
    if ($msg -notmatch "Player2" -or $msg -notmatch "exited") { return "message '$msg'" }
    if ($t.Elapsed.TotalSeconds -gt 15) { return "took $([int]$t.Elapsed.TotalSeconds) s (timeout not cut short)" }
    if ($code -ne 1) { return "exit code $code" }
    $j = Json $d
    if (-not ($j.problems | Where-Object { $_ -match "Player2" })) { return "problem not in result.json" }
}

# 4. A [FATAL] line in a copy's log fails the wait and is quoted.
Case "fatal line stops the wait" {
    param($d)
    $log = Join-Path $d "p1.log"
    $p = StandIn $log -then "[IO.File]::AppendAllText('$log', '[FATAL] Call to invalid or unregistered function 0'+[char]13+[char]10)" -afterTicks 2
    $msg = ""
    try {
        Start-Rig -Name selftest -Out $d -Lock "" -CrashDir (Join-Path $d "crash")
        Add-RigCopy -Name Player1 -Log $log -Process $p
        try { Until "never" 20 { $false } } catch { $msg = $_.Exception.Message }
        $null = Complete-Rig -Failure $msg
    } finally { Stop $p }
    if ($msg -notmatch "unregistered function") { return "message '$msg'" }
}

# 5. A crash file that appears during the run is reported with its exception and the first
#    guest function of the stack, and copied into <Out>\crashes. One there before the run is not.
Case "new crash file is reported, old one ignored" {
    param($d)
    $crash = Join-Path $d "crash"
    New-Item -ItemType Directory -Force $crash | Out-Null
    Set-Content (Join-Path $crash "crash_20260101-000000.txt") "exception: 0xC0000005 access violation at nhllegacy.exe+0x10 sub_81111111+0x4"
    $msg = ""
    Start-Rig -Name selftest -Out $d -Lock "" -CrashDir $crash
    Start-Sleep -Milliseconds 300
    try { Until "nothing yet" 2 { $false } } catch { $msg = $_.Exception.Message }
    if ($msg -match "crash") { return "old crash file reported: $msg" }
    Set-Content (Join-Path $crash "crash_20260101-000100.txt") @(
        "RinkSide crash report", "version: test",
        "exception: 0xC0000005 access violation at nhllegacy.exe+0x1234 (near sub_828C20F8+0x1A4?)",
        "  read of 0000000000000004", "stack:", "  #00 nhllegacy.exe+0x1234 sub_828C20F8+0x1A4", "  #01 nhllegacy.exe+0x99 sub_82000000+0x8")
    $msg = ""
    try { Until "never" 10 { $false } } catch { $msg = $_.Exception.Message }
    $null = Complete-Rig -Failure $msg
    if ($msg -notmatch "access violation" -or $msg -notmatch "sub_828C20F8") { return "message '$msg'" }
    if (-not (Test-Path (Join-Path $d "crashes\crash_20260101-000100.txt"))) { return "crash file not copied to <Out>\crashes" }
    if (Test-Path (Join-Path $d "crashes\crash_20260101-000000.txt")) { return "old crash file copied" }
}

# 6. A desync line fails the wait (sync-check differed).
Case "desync line stops the wait" {
    param($d)
    $log = Join-Path $d "p1.log"
    Set-Content $log "[info] start"
    Start-Rig -Name selftest -Out $d -Lock "" -CrashDir (Join-Path $d "crash")
    Add-RigCopy -Name Player1 -Log $log
    Add-Content $log "[sync-check] 120 records compared, 3 differed"
    $msg = ""
    try { Until "never" 10 { $false } } catch { $msg = $_.Exception.Message }
    $null = Complete-Rig -Failure $msg
    if ($msg -notmatch "3 differed") { return "message '$msg'" }
}

# 7. "0 differed" is not a desync.
Case "zero differed is fine" {
    param($d)
    $log = Join-Path $d "p1.log"
    Set-Content $log "[sync-check] 120 records compared, 0 differed"
    Start-Rig -Name selftest -Out $d -Lock "" -CrashDir (Join-Path $d "crash")
    Add-RigCopy -Name Player1 -Log $log
    Until "a poll" 5 { $true }
    if ((Complete-Rig) -ne 0) { return "run failed" }
}

# 8. A hang: the log stops growing for longer than -QuietSec while the process is still up.
Case "silent copy is a hang" {
    param($d)
    $log = Join-Path $d "p1.log"
    $p = StandIn $log -everyMs 200 -then "Start-Sleep 600" -afterTicks 2
    $msg = ""
    try {
        Start-Rig -Name selftest -Out $d -Lock "" -CrashDir (Join-Path $d "crash")
        Add-RigCopy -Name Player1 -Log $log -Process $p -QuietSec 3
        try { Until "never" 20 { $false } } catch { $msg = $_.Exception.Message }
        $null = Complete-Rig -Failure $msg
    } finally { Stop $p }
    if ($msg -notmatch "Player1" -or $msg -notmatch "silent") { return "message '$msg'" }
}

# 9. A half-written last line is not matched until it is finished (the game writes in pieces).
Case "half-written line waits for its end" {
    param($d)
    $log = Join-Path $d "p1.log"
    [IO.File]::WriteAllText($log, "[FATAL] half")
    Start-Rig -Name selftest -Out $d -Lock "" -CrashDir (Join-Path $d "crash")
    Add-RigCopy -Name Player1 -Log $log
    Until "a poll" 5 { $true }   # the unfinished line is not read yet
    [IO.File]::AppendAllText($log, " written`r`n")
    $msg = ""
    try { Until "never" 5 { $false } } catch { $msg = $_.Exception.Message }
    $null = Complete-Rig -Failure $msg
    if ($msg -notmatch "half written") { return "message '$msg'" }
}

# 10. The run budget: a wait past it throws "over the budget".
Case "budget stops the run" {
    param($d)
    Start-Rig -Name selftest -Out $d -Lock "" -CrashDir (Join-Path $d "crash") -Budget 2
    $msg = ""
    try { Until "never" 30 { $false } } catch { $msg = $_.Exception.Message }
    $null = Complete-Rig -Failure $msg
    if ($msg -notmatch "budget") { return "message '$msg'" }
}

# 11. Lock: taken, its owner written into it, released by Complete-Rig.
Case "lock taken and released" {
    param($d)
    $lock = Join-Path $d "game-run.lock"
    Start-Rig -Name selftest -Out $d -Lock $lock -CrashDir (Join-Path $d "crash")
    if (-not (Test-Path $lock)) { return "no lock file" }
    if ((Get-Content -Raw $lock) -notmatch "pid=$PID") { return "owner not in the lock" }
    $null = Complete-Rig
    if (Test-Path $lock) { return "lock left behind" }
}

# 12. A stale lock (its owner process is gone) is removed instead of waited on forever.
Case "stale lock removed" {
    param($d)
    $lock = Join-Path $d "game-run.lock"
    $dead = Start-Process $ps -ArgumentList "-NoProfile", "-Command", "exit 0" -PassThru -WindowStyle Hidden
    $dead.WaitForExit()
    Set-Content $lock "pid=$($dead.Id) rig=crashed started=2026-01-01T00:00:00Z"
    $t = [Diagnostics.Stopwatch]::StartNew()
    Start-Rig -Name selftest -Out $d -Lock $lock -LockWaitSec 30 -CrashDir (Join-Path $d "crash")
    $null = Complete-Rig
    if ($t.Elapsed.TotalSeconds -gt 10) { return "waited $([int]$t.Elapsed.TotalSeconds) s on a stale lock" }
}

# 13. A lock held by a live process is waited on and gives up after -LockWaitSec.
Case "live lock waited on" {
    param($d)
    $lock = Join-Path $d "game-run.lock"
    $holder = Start-Process $ps -ArgumentList "-NoProfile", "-Command", "Start-Sleep 120" -PassThru -WindowStyle Hidden
    try {
        # started = now, after the holder started: a live owner, not a reused pid.
        Set-Content $lock "pid=$($holder.Id) rig=other started=$((Get-Date).ToUniversalTime().ToString('o'))"
        $msg = ""
        try { Start-Rig -Name selftest -Out $d -Lock $lock -LockWaitSec 3 -LockRetrySec 1 -CrashDir (Join-Path $d "crash") }
        catch { $msg = $_.Exception.Message }
        if ($msg -notmatch "lock") { return "did not give up on the lock ('$msg')" }
        if (-not (Test-Path $lock)) { return "removed a live lock" }
    } finally { Stop $holder }
}

# 14. RINKSIDE_RIG_LOCK names the lock when -Lock is not passed.
Case "lock path from the environment" {
    param($d)
    $lock = Join-Path $d "env.lock"
    $env:RINKSIDE_RIG_LOCK = $lock
    try {
        Start-Rig -Name selftest -Out $d -CrashDir (Join-Path $d "crash")
        $had = Test-Path $lock
        $null = Complete-Rig
    } finally { Remove-Item Env:RINKSIDE_RIG_LOCK }
    if (-not $had) { return "lock not at RINKSIDE_RIG_LOCK" }
}

# 15. Send-Pad retries while the game holds the pad file, and gives up with an error after that.
Case "pad file retry" {
    param($d)
    $pad = Join-Path $d "pad.txt"
    Set-Content $pad ""
    $ready = Join-Path $d "held"
    # Another process holds the file exclusively for 800 ms, as the game does mid-rewrite.
    $holder = Start-Process $ps -PassThru -WindowStyle Hidden -ArgumentList "-NoProfile", "-Command",
        "`$f = [IO.File]::Open('$pad', 'Open', 'ReadWrite', 'None'); Set-Content '$ready' x; Start-Sleep -Milliseconds 800; `$f.Dispose()"
    try {
        $end = (Get-Date).AddSeconds(10)
        while (-not (Test-Path $ready) -and (Get-Date) -lt $end) { Start-Sleep -Milliseconds 50 }
        if (-not (Test-Path $ready)) { return "holder never took the file" }
        Send-Pad $pad @("A", "wait 100")
    } finally { Stop $holder }
    $text = Get-Content -Raw $pad
    if ($text -notmatch "A\r?\nwait 100") { return "pad file holds '$text'" }
    # Held for longer than the retries: an error, not a silent drop.
    $holder = Start-Process $ps -PassThru -WindowStyle Hidden -ArgumentList "-NoProfile", "-Command",
        "`$f = [IO.File]::Open('$pad', 'Open', 'ReadWrite', 'None'); Set-Content '$ready-2' x; Start-Sleep 30"
    try {
        $end = (Get-Date).AddSeconds(10)
        while (-not (Test-Path "$ready-2") -and (Get-Date) -lt $end) { Start-Sleep -Milliseconds 50 }
        $threw = $false
        try { Send-Pad $pad @("B") -Tries 5 } catch { $threw = $true }
        if (-not $threw) { return "a pad write that never landed did not throw" }
    } finally { Stop $holder }
}

# 16. Steps are in summary.txt with elapsed seconds and in result.json.
Case "steps recorded" {
    param($d)
    Start-Rig -Name selftest -Out $d -Lock "" -CrashDir (Join-Path $d "crash")
    Say "first step"
    $null = Complete-Rig
    if ((Get-Content (Join-Path $d "summary.txt") -Raw) -notmatch "\[selftest\s+\d+s\] first step") { return "summary line" }
    if (-not ((Json $d).steps | Where-Object { $_.text -eq "first step" })) { return "result.json steps" }
}

if (-not $Keep) { Remove-Item -Recurse -Force $root -ErrorAction SilentlyContinue }
if ($failures) { Write-Host "$failures failed"; exit 1 }
Write-Host "all passed"
