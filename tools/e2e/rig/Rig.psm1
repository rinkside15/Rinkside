# Shared base for the E2E rigs in tools\ (documentation/workflows/rig-test-plan.md items 1.2-1.4
# and 2.1-2.3; reasoning in documentation/workflows/test-optimization-guide.md). One copy of what
# every rig used to paste in (Say, Verdict, Send, Until), plus what none had in common: the
# game-run lock with stale-lock detection, crash / hang / desync watchdogs on every wait, and a
# machine-readable result.json beside summary.txt.
#
#   Import-Module (Join-Path $PSScriptRoot "rig\Rig.psm1") -Force -DisableNameChecking
#   Start-Rig -Name otp-match -Out $Out -Exe $exePath -Budget 570
#   try {
#       ... start servers and copies ...
#       Add-RigCopy -Name Player1 -Log $log1 -Process $proc1 -QuietSec 60
#       Add-RigLog  -Name blaze -Path $blazeLog -Patterns 'Unhandled exception'
#       Until "Player1 signed in" 90 { [bool](LogMatch $blazeLog "Player1: logged in") }
#       Verdict "play started" $ok
#       ... stop everything ...
#       $code = Complete-Rig
#   } catch { $code = Complete-Rig -Failure $_.Exception.Message }
#   exit $code
#
# Exit codes (Complete-Rig): 0 = every check passed, 1 = a check or the run failed, 2 = setup or
# machine failure (Complete-Rig -Setup), so a suite can tell "the game broke" from "the PC did".
#
# Self-test (stand-in copies, no game): tools\e2e\rig\test_rig.ps1. Failure modes it covers, listed
# before this module was written (AGENTS.md):
#   1  a check fails but the run "completes": the result must be FAIL, exit 1
#   2  a copy's process dies during a wait: noticed at the next poll (not at the wait's timeout),
#      the copy named
#   3  a copy logs [FATAL] and keeps its process (the runtime's own fatal path): fails the wait
#   4  a crash file (logs\crash_<UTC>.txt, shared/diagnostics/crash_report.cpp) appears: reported with its
#      exception line and first guest function, copied into <Out>\crashes; files from before the
#      run are not reported. All copies share the exe's logs\ folder, so a crash is not tied to a copy
#   5  a desync line ([sync-check] ... N>0 differed, out of step, the game rewinds, [sync-vote]
#      ... differ) fails the wait; "0 differed" does not
#   6  a copy hangs: process up, log silent for -QuietSec (off unless set; the game's fps line
#      comes every second in play, menus can be quieter)
#   7  a half-written last line is not read until its newline (LogMatch, tools/e2e/logscan.ps1)
#   8  the run overruns its -Budget: the next wait throws
#   9  the lock: taken exclusively with its owner (pid, rig, start) written in; released only by
#      its owner; a lock whose owner process is gone (or was started after the lock, a reused
#      pid) is stale and removed; a live one is waited on (-LockRetrySec) and given up on after
#      -LockWaitSec; an old-style empty lock (rigs not yet on this module) counts as live
#  10  the pad file is held by the game mid-rewrite: Send-Pad retries, then throws (a silently
#      dropped press desynchronises the whole script)
#  11  secrets in the environment (tokens, keys, tickets, passwords) must not reach result.json
#  12  a copy the rig closes on purpose is not a crash: Remove-RigCopy first, and the final sweep
#      in Complete-Rig checks crash files and log lines only, not processes
#      (-QuitOk: an exit with code 0 is left to the rig, e.g. the menu monkey choosing Exit Game)
#  13  the picture freezes while the log keeps growing (a guest thread deadlocked, the host still
#      logging): -FrozenSec fails when no new [nhl-vk-fps] line with fps >= 1 came for that long
#      (off unless set; counted from the first fps line, so boot before the renderer is not judged)
$ErrorActionPreference = "Stop"
. (Join-Path (Split-Path $PSScriptRoot) "logscan.ps1")   # LogMatch, exported below

$script:R = $null

# Begins a run: clock, <Out>, summary.txt, lock, crash folder baseline.
#   -Lock: lock file; not passed = $env:RINKSIDE_RIG_LOCK, else %TEMP%\RinkSide-game-run.lock;
#          "" = no lock (rigs without game windows)
#   -CrashDir: where crash files appear; default <exe folder>\logs when -Exe is given
#   -OnStuck: run when a wait times out (e.g. { Both @("shot p_99_stuck"); Start-Sleep 2 })
function Start-Rig {
    param(
        [Parameter(Mandatory = $true)][string]$Name,
        [Parameter(Mandatory = $true)][string]$Out,
        $Lock,
        [string]$Exe = "",
        [string]$CrashDir = "",
        [int]$Budget = 0,
        [int]$LockWaitSec = 3600,
        [int]$LockRetrySec = 15,
        [string]$Seed = "",
        [scriptblock]$OnStuck = $null
    )
    New-Item -ItemType Directory -Force $Out | Out-Null
    if (-not $PSBoundParameters.ContainsKey("Lock")) {
        $Lock = & "$PSScriptRoot\default_lock.ps1"
    }
    if (-not $CrashDir -and $Exe) { $CrashDir = Join-Path (Split-Path $Exe) "logs" }
    $script:R = @{
        Name = $Name; Out = $Out; Summary = Join-Path $Out "summary.txt"; Exe = $Exe; Seed = $Seed
        Clock = [Diagnostics.Stopwatch]::StartNew(); Budget = $Budget; OnStuck = $OnStuck
        Lock = [string]$Lock; LockOwned = $false; LockId = ""
        CrashDir = $CrashDir; CrashSeen = @{}; Crashes = New-Object Collections.ArrayList
        Copies = [ordered]@{}; Logs = [ordered]@{}
        Steps = New-Object Collections.ArrayList; Checks = New-Object Collections.ArrayList
        Problems = New-Object Collections.ArrayList; Reported = @{}
        Started = (Get-Date).ToUniversalTime().ToString("o"); Info = [ordered]@{}
    }
    Set-Content -Path $R.Summary -Value @() -Encoding utf8
    if ($CrashDir -and (Test-Path $CrashDir)) {
        foreach ($f in Get-ChildItem $CrashDir -Filter "crash_*.txt") { $R.CrashSeen[$f.Name] = $true }
    }
    if ($R.Lock) { Enter-RigLock $LockWaitSec $LockRetrySec }
    $R.Clock.Restart()   # the budget counts from taking the lock, as the rigs did
}

function Get-RigSeconds { [int]$R.Clock.Elapsed.TotalSeconds }

# A timed step line in summary.txt (and on screen).
function Say([string]$text) {
    $line = "[{0} {1,4}s] {2}" -f $R.Name, (Get-RigSeconds), $text
    Write-Host $line
    Add-Content -Path $R.Summary -Value $line -Encoding utf8
    $null = $R.Steps.Add([ordered]@{ t = Get-RigSeconds; text = $text })
}

# One PASS/FAIL check for the verdict block. Names should stay stable across runs (history, flake rates).
function Verdict([string]$what, $pass, [string]$detail = "") {
    $null = $R.Checks.Add([ordered]@{ name = $what; pass = [bool]$pass; detail = $detail })
}

# Watch a game copy: its process (exit), its log ([FATAL], desync lines, silence).
function Add-RigCopy {
    param(
        [Parameter(Mandatory = $true)][string]$Name,
        [Parameter(Mandatory = $true)][string]$Log,
        $Process = $null,
        [int]$QuietSec = 0,
        [int]$FrozenSec = 0,
        [switch]$QuitOk
    )
    if ($Process -is [int]) { $Process = Get-Process -Id $Process -ErrorAction SilentlyContinue }
    if ($Process) { $null = $Process.Handle }   # keeps the exit code readable after exit
    $R.Copies[$Name] = @{ Log = $Log; Process = $Process; QuietSec = $QuietSec; Size = -1L; GrewAt = $R.Clock.Elapsed.TotalSeconds
        FrozenSec = $FrozenSec; FpsHit = $null; FpsOkAt = -1.0; QuitOk = [bool]$QuitOk }
    Add-RigLog -Name $Name -Path $Log -Patterns (Get-RigCopyPatterns)
}

# The copy is closing on purpose (end of a scenario): no more exit or silence checks for it.
function Remove-RigCopy([string]$Name) { $R.Copies.Remove($Name) }

# The log lines that fail a run in a game copy's log.
function Get-RigCopyPatterns {
    @(
        '\[FATAL\].*',
        '\[sync-check\] \d+ records compared, [1-9]\d* differed',
        '\[sync-check\] record .* out of step.*',
        '\[sync-check\] record .* the game rewinds.*',
        '\[sync-vote\] record .* differ.*'
    )
}

# Watch any other log (Blaze, relay, match server) for lines that fail the run.
function Add-RigLog {
    param([Parameter(Mandatory = $true)][string]$Name, [Parameter(Mandatory = $true)][string]$Path, [string[]]$Patterns)
    $R.Logs[$Name] = @{ Path = $Path; Patterns = $Patterns }
}

# Every problem the watchdogs see now (strings; each reported once). -NoProcess: skip process
# exits and silence (the final sweep, after the rig has closed the copies).
function Get-RigProblems([switch]$NoProcess) {
    $found = New-Object Collections.ArrayList
    if (-not $NoProcess) {
        $now = $R.Clock.Elapsed.TotalSeconds
        foreach ($name in @($R.Copies.Keys)) {
            $c = $R.Copies[$name]
            if ($c.Process -and $c.Process.HasExited) {
                $code = try { $c.Process.ExitCode } catch { "?" }
                # -QuitOk: the rig itself decides about a clean exit (the menu monkey may pick Exit Game).
                if (-not ($c.QuitOk -and $code -eq 0)) { $null = $found.Add("$name exited (code $code)") }
                continue
            }
            if ($c.QuietSec -gt 0) {
                $size = try { (Get-Item $c.Log -ErrorAction Stop).Length } catch { 0L }
                if ($size -ne $c.Size) { $c.Size = $size; $c.GrewAt = $now }
                elseif ($now - $c.GrewAt -ge $c.QuietSec) { $null = $found.Add("$name silent for $($c.QuietSec) s (log not growing, process up: hung?)") }
            }
            if ($c.FrozenSec -gt 0) {
                # LogMatch -Last hands back the same Match until a newer line matches.
                $m = LogMatch $c.Log '\[nhl-vk-fps\] fps=([\d.]+)' -Last
                if ($m -and -not [object]::ReferenceEquals($m, $c.FpsHit)) {
                    $c.FpsHit = $m
                    if ([double]$m.Groups[1].Value -ge 1) { $c.FpsOkAt = $now }
                    elseif ($c.FpsOkAt -lt 0) { $c.FpsOkAt = $now }
                }
                if ($c.FpsOkAt -ge 0 -and $now - $c.FpsOkAt -ge $c.FrozenSec) {
                    $null = $found.Add("$name picture frozen for $($c.FrozenSec) s (no frames presented, process up: hung?)")
                }
            }
        }
    }
    foreach ($name in @($R.Logs.Keys)) {
        $l = $R.Logs[$name]
        foreach ($p in $l.Patterns) {
            $m = LogMatch $l.Path $p
            if ($m) { $null = $found.Add("$name`: $($m.Value)") }
        }
    }
    foreach ($c in Get-RigNewCrashes) { $null = $found.Add("crash report $($c.File): $($c.Summary)") }
    $new = @($found | Where-Object { -not $R.Reported.ContainsKey($_) })
    foreach ($p in $new) { $R.Reported[$p] = $true; $null = $R.Problems.Add($p) }
    $new
}

# Crash files that appeared since Start-Rig: copied to <Out>\crashes, summarised from their
# "exception:" line and the first guest function named in the file.
function Get-RigNewCrashes {
    if (-not $R.CrashDir -or -not (Test-Path $R.CrashDir)) { return @() }
    $new = @()
    foreach ($f in Get-ChildItem $R.CrashDir -Filter "crash_*.txt") {
        if ($R.CrashSeen.ContainsKey($f.Name)) { continue }
        $R.CrashSeen[$f.Name] = $true
        $text = Read-RigShared $f.FullName   # the game may still be writing it
        $ex = ([regex]::Match($text, '(?m)^exception: (.*)$')).Groups[1].Value.Trim()
        $fn = ([regex]::Match($text, 'sub_[0-9A-Fa-f]{8}\+0x[0-9A-Fa-f]+')).Value
        $summary = if ($ex) { $ex } else { "(no exception line yet)" }
        if ($fn -and $summary -notmatch [regex]::Escape($fn)) { $summary += " [$fn]" }
        $crash = [ordered]@{ File = $f.Name; Path = $f.FullName; Exception = $ex; GuestFunction = $fn; Summary = $summary }
        $null = $R.Crashes.Add($crash)
        Copy-RigCrash $crash
        $new += $crash
    }
    $new
}
# A file another process holds open for writing (a crash report being written, a live log).
function Read-RigShared([string]$path) {
    try {
        $fs = [IO.File]::Open($path, "Open", "Read", "ReadWrite, Delete")
        try { (New-Object IO.StreamReader $fs).ReadToEnd() } finally { $fs.Dispose() }
    } catch { "" }
}
function Copy-RigCrash($crash) {
    $dir = Join-Path $R.Out "crashes"
    New-Item -ItemType Directory -Force $dir | Out-Null
    $text = Read-RigShared $crash.Path
    if ($text) { [IO.File]::WriteAllText((Join-Path $dir $crash.File), $text) }
}

# Throws on the first watchdog problem or an overrun budget.
function Assert-RigHealthy {
    $p = @(Get-RigProblems)
    if ($p.Count) { throw ($p -join "; ") }
    if ($R.Budget -gt 0 -and $R.Clock.Elapsed.TotalSeconds -ge $R.Budget) { throw "over the $($R.Budget) s budget" }
}

# A pause that still watches: sleeps in 0.5 s steps, checking the watchdogs and the budget.
function Pause-Rig([double]$seconds) {
    $end = $R.Clock.Elapsed.TotalSeconds + $seconds
    do {
        Assert-RigHealthy
        $left = $end - $R.Clock.Elapsed.TotalSeconds
        if ($left -gt 0) { Start-Sleep -Milliseconds ([int]([Math]::Min(0.5, $left) * 1000)) }
    } while ($R.Clock.Elapsed.TotalSeconds -lt $end)
}

# Polls $cond every 0.5 s; every poll first runs the watchdogs (a crash or desync fails at once,
# not at the timeout). After $max seconds runs -OnStuck and throws "no <what> after <max> s".
function Until([string]$what, [int]$max, [scriptblock]$cond) {
    $end = $R.Clock.Elapsed.TotalSeconds + $max
    while ($true) {
        Assert-RigHealthy
        if (& $cond) { break }
        if ($R.Clock.Elapsed.TotalSeconds -ge $end) {
            if ($R.OnStuck) { try { & $R.OnStuck } catch { } }
            throw "no $what after $max s"
        }
        Start-Sleep -Milliseconds 500
    }
    Say $what
}

# Appends lines to a dev-pad command file (shared/diagnostics/dev_pad.cpp). The game empties the file while it
# runs, so it can be held for a moment (IOException, "Stream was not readable"): retried every
# 100 ms, then throws.
function Send-Pad([string]$path, [string[]]$lines, [int]$Tries = 20) {
    for ($try = 1; ; $try++) {
        try { Add-Content -Path $path -Value ($lines -join "`r`n"); return }
        catch { if ($try -ge $Tries) { throw "pad file $path still held after $Tries tries: $($_.Exception.Message)" }; Start-Sleep -Milliseconds 100 }
    }
}

# Extra top-level fields for result.json (artifacts, repro, coverage, scenario, tier). Strings,
# numbers, lists and hashtables; a key set twice keeps the last value.
function Set-RigInfo([string]$key, $value) { $R.Info[$key] = $value }

# One offline game copy for rigs that need no servers (menu monkey, determinism check, boot smoke).
# Fresh user-data dir from -Profile (copied, never used in place, so a run cannot spoil the
# template), English remembered (no language picker), the scripted pad, light settings through
# the environment (tools\e2e\online_local.ps1 NHL_TEST_LIGHT: nothing written next to the exe), fast
# boot, asset opens and the ActionScript trace logged (Get-RigScreen reads the screen from them).
# Registers the copy with the watchdogs and returns @{ Process; Log; Pad; User; Dir }.
#   -Env: extra NHL_* variables for this copy (hashtable); set in this session, as Start-Process
#         passes the session's environment on
function Start-RigGame {
    param(
        [Parameter(Mandatory = $true)][string]$Exe,
        [Parameter(Mandatory = $true)][string]$GameRoot,
        [Parameter(Mandatory = $true)][string]$Dir,
        [string]$Profile = "",
        [string]$Cache = "",
        [hashtable]$Env = @{},
        [string]$Name = "Player1",
        [int]$QuietSec = 60,
        [int]$FrozenSec = 30,
        [switch]$QuitOk,
        [switch]$Heavy
    )
    if (-not (Test-Path $Exe)) { throw "build not found: $Exe" }
    if (-not (Test-Path $GameRoot)) { throw "game files not found: $GameRoot" }
    New-Item -ItemType Directory -Force $Dir | Out-Null
    $user = Join-Path $Dir "user"
    if (Test-Path $user) { Remove-Item -Recurse -Force $user }
    if ($Profile) {
        if (-not (Test-Path $Profile)) { throw "profile template not found: $Profile" }
        Copy-Item -Recurse $Profile $user
    } else { New-Item -ItemType Directory -Force $user | Out-Null }
    $lang = Join-Path $user "language.txt"
    if (-not (Test-Path $lang)) { Set-Content -Path $lang -Value "0" -Encoding ascii }
    if (-not $Cache) { $Cache = Join-Path $Dir "cache" }
    New-Item -ItemType Directory -Force $Cache | Out-Null
    $log = Join-Path $Dir "game.log"
    $pad = Join-Path $Dir "pad.txt"
    Set-Content -Path $pad -Value "" -Encoding ascii
    $vars = @{
        NHL_VK_BACKEND = "1"; NHL_DEV_PAD = $pad; NHL_FAST_BOOT = "4"; NHL_LOG_ASSET_OPENS = "1"; NHL_APT_TRACE = "1"
        NHL_ONLINE = $null; NHL_NETPLAY = $null; NHL_DEV_PAD_REAL = $null
    }
    if (-not $Heavy) {
        $vars += @{ NHL_VK_FULLSCREEN = "0"; NHL_VK_WINDOW = "640x360"; NHL_VK_SS = "1"; NHL_VK_SHADOW_FILTER = "0"; NHL_VK_SHADOW_BLUR = "0" }
    }
    foreach ($k in $Env.Keys) { $vars[$k] = $Env[$k] }
    foreach ($k in $vars.Keys) {
        if ($null -eq $vars[$k]) { Remove-Item "Env:$k" -ErrorAction SilentlyContinue } else { Set-Item "Env:$k" ([string]$vars[$k]) }
    }
    $gameArgs = @("--game_data_root", "`"$GameRoot`"", "--user_data_root", "`"$user`"",
        "--cache_root", "`"$Cache`"", "--log_file", "`"$log`"")
    $p = Start-Process -FilePath $Exe -WorkingDirectory $Dir -PassThru -ArgumentList $gameArgs
    if (-not $Heavy) { try { $p.PriorityClass = "BelowNormal" } catch { } }
    Add-RigCopy -Name $Name -Log $log -Process $p -QuietSec $QuietSec -FrozenSec $FrozenSec -QuitOk:$QuitOk
    Say "$Name started (pid $($p.Id)) in $Dir"
    @{ Process = $p; Log = $log; Pad = $pad; User = $user; Dir = $Dir; Name = $Name }
}

# Draw count of the last [nhl-vk-fps] line: ~55 on the title, 85+ in menus, 1000+ on the ice.
function Get-RigDraws([string]$log) {
    $m = LogMatch $log "draws/frame=(\d+)" -Last
    if ($m) { [int]$m.Groups[1].Value } else { 0 }
}

# The front-end screen a copy shows now, from the ActionScript trace (NHL_APT_TRACE, on in
# Start-RigGame): the screen manager logs "changeMainScreen() [sScreenId, objContextData] <id>,..."
# on every change, forward or back (e.g. "game/screens/playNow/01_selectTeams08"), and a popup on
# top shows as "popup:<strId>" until "[stdPopup] close() stack is clear". Before the first change
# (boot flow) it falls back to the last screen file opened (asset opens). "" = nothing yet.
function Get-RigScreen([string]$log) {
    # One scan over the three events says which came last; a second keeps the latest main screen
    # (one poll's chunk can hold a screen change and then a popup).
    # Menus (the main menu and its sub-lists) are not screens to the manager: "loadMenuData <name>"
    # marks one, shown as "menu:<name>".
    $last = LogMatch $log '(changeMainScreen\(\) \[sScreenId, objContextData\] [^,\s]+|loadMenuData \S+|\[stdPopup\] showByObj: strId = (\S+)|\[stdPopup\] close\(\) stack is clear)' -Last
    $main = LogMatch $log '(?:changeMainScreen\(\) \[sScreenId, objContextData\] ([^,\s]+)|\[apt\] loadMenuData (\S+))' -Last
    if ($last -and $last.Groups[2].Success) { return "popup:" + $last.Groups[2].Value }
    if ($main -and $main.Groups[1].Success) { return $main.Groups[1].Value }
    if ($main -and $main.Groups[2].Success) { return "menu:" + $main.Groups[2].Value }
    $m = LogMatch $log '\[asset-open\] fe\\ion\\(\S*\\screens\\\S+)\.big' -Last
    if ($m) { $m.Groups[1].Value -replace '\\', '/' } else { "" }
}

# From launch to the main menu with the watchdogs on: the title takes START only once boot loading
# ends, and pressing stops when the main menu background loads (a START on the menu itself would
# open Play Now). Fails with a screenshot after $max s.
function Wait-RigMainMenu($game, [int]$max = 180) {
    $log = $game.Log
    Until "$($game.Name) title" $max { (Get-RigDraws $log) -ge 55 }
    $t = @{ next = 0; presses = 0 }  # a table: the block below can't change plain variables out here
    Until "$($game.Name) main menu" $max {
        # The game opening it ("\"); the start-up patches name the same file with "/".
        if (LogMatch $log "\\nhlmainmenubackground\.big") { return (Get-RigDraws $log) -ge 85 }
        if ($R.Clock.Elapsed.TotalSeconds -ge $t.next) {
            # After a few tries also A: the autosave notice, where START does nothing.
            Send-Pad $game.Pad $(if (++$t.presses -gt 5) { @("START", "wait 1000", "A") } else { @("START") })
            $t.next = $R.Clock.Elapsed.TotalSeconds + 3
        }
        $false
    }
}

# Asks a copy for a screenshot (<pad dir>\<name>.png) and waits up to 5 s for it.
function Save-RigShot($game, [string]$name) {
    $png = Join-Path (Split-Path $game.Pad) "$name.png"
    try { Send-Pad $game.Pad @("shot $name") } catch { return $null }
    $end = (Get-Date).AddSeconds(5)
    while (-not (Test-Path $png) -and (Get-Date) -lt $end -and -not $game.Process.HasExited) { Start-Sleep -Milliseconds 200 }
    if (Test-Path $png) { $png } else { $null }
}

# Closes a copy on purpose (not a crash): leaves the watchdogs' process checks first.
function Stop-RigGame($game) {
    Remove-RigCopy $game.Name
    if ($game.Process -and -not $game.Process.HasExited) {
        try { $game.Process.Kill(); $game.Process.WaitForExit(10000) | Out-Null } catch { }
    }
}

# Ends the run: a last watchdog sweep (crash files and log lines), the verdict block in
# summary.txt, result.json, the lock released. Returns the exit code (0 pass, 1 fail, 2 setup).
#   -Failure: why the run stopped early (the caught exception's message)
#   -Setup:   the failure was the machine or set-up, not the game
function Complete-Rig([string]$Failure = "", [switch]$Setup) {
    foreach ($p in @(Get-RigProblems -NoProcess)) { if (-not $Failure) { $Failure = $p } }
    foreach ($c in $R.Crashes) { Copy-RigCrash $c }   # a crash file may have been half written when first seen
    if ($Failure) {
        Say "FAILED: $Failure"
        if (-not $R.Reported.ContainsKey($Failure)) { $null = $R.Problems.Add($Failure) }
    }
    Verdict "run completed" (-not $Failure) $Failure
    $pass = -not @($R.Checks | Where-Object { -not $_.pass }).Count
    $secs = Get-RigSeconds
    $code = if ($pass) { 0 } elseif ($Setup) { 2 } else { 1 }
    $block = @("", ("result: {0} in {1} s" -f $(if ($pass) { "PASS" } else { "FAIL" }), $secs))
    foreach ($c in $R.Checks) {
        $block += "{0} {1}{2}" -f $(if ($c.pass) { "PASS" } else { "FAIL" }), $c.name, $(if ($c.detail) { ": $($c.detail)" } else { "" })
    }
    Add-Content -Path $R.Summary -Value $block -Encoding utf8
    Write-Host ($block -join "`n")
    $result = [ordered]@{
        rig = $R.Name; result = $(if ($pass) { "PASS" } elseif ($Setup) { "SETUP" } else { "FAIL" }); exit_code = $code
        seconds = $secs; started_utc = $R.Started; host = $env:COMPUTERNAME
        build = (Get-RigBuild); seed = $R.Seed; env = (Get-RigEnv)
        checks = @($R.Checks); problems = @($R.Problems)
        crashes = @($R.Crashes | ForEach-Object { [ordered]@{ file = $_.File; exception = $_.Exception; guest_function = $_.GuestFunction } })
        steps = @($R.Steps)
    }
    foreach ($k in $R.Info.Keys) { $result[$k] = $R.Info[$k] }
    # UTF-8 without a BOM, so Python's json.load reads it as is.
    [IO.File]::WriteAllText((Join-Path $R.Out "result.json"), ($result | ConvertTo-Json -Depth 6), (New-Object Text.UTF8Encoding $false))
    Exit-RigLock
    $code
}

# The exe's path, size, time and a short SHA-256 (the build a replay or a history entry names).
function Get-RigBuild {
    if (-not $R.Exe -or -not (Test-Path $R.Exe)) { return $null }
    $f = Get-Item $R.Exe
    $hash = try { (Get-FileHash $f.FullName -Algorithm SHA256).Hash.Substring(0, 16).ToLower() } catch { "" }
    [ordered]@{ exe = $f.FullName; sha256_16 = $hash; bytes = $f.Length; modified_utc = $f.LastWriteTimeUtc.ToString("o") }
}

# NHL_* and RINKSIDE_* variables of this session, without anything that looks like a secret.
function Get-RigEnv {
    $vars = [ordered]@{}
    foreach ($e in Get-ChildItem Env: | Where-Object { $_.Name -match '^(NHL_|RINKSIDE_)' } | Sort-Object Name) {
        if ($e.Name -match 'TOKEN|KEY|TICKET|PASSWORD|SECRET') { $vars[$e.Name] = "(hidden)" } else { $vars[$e.Name] = $e.Value }
    }
    $vars
}

# The game-run lock (one rig with game windows at a time): a file created exclusively, holding
# "pid=<pid> rig=<name> started=<UTC>" so a later rig can tell a crashed owner from a live one.
function Enter-RigLock([int]$waitSec, [int]$retrySec) {
    $path = $R.Lock
    $dir = Split-Path $path
    if ($dir -and -not (Test-Path $dir)) { New-Item -ItemType Directory -Force $dir | Out-Null }
    $id = "pid=$PID rig=$($R.Name) started=$((Get-Date).ToUniversalTime().ToString('o'))"
    $waited = [Diagnostics.Stopwatch]::StartNew()
    $said = $false
    while ($true) {
        try {
            $fs = [IO.File]::Open($path, "CreateNew", "Write", "None")
            try { $b = [Text.Encoding]::ASCII.GetBytes($id); $fs.Write($b, 0, $b.Length) } finally { $fs.Dispose() }
            $R.LockOwned = $true; $R.LockId = $id
            return
        } catch [IO.IOException] { }
        $owner = try { [IO.File]::ReadAllText($path) } catch { "" }
        if (Test-RigLockStale $owner) {
            Write-Host "[$($R.Name)] removing stale lock $path ($owner)"
            Remove-Item $path -Force -ErrorAction SilentlyContinue
            continue
        }
        if ($waited.Elapsed.TotalSeconds -ge $waitSec) {
            throw "game-run lock $path still held after $waitSec s by: $(if ($owner) { $owner } else { '(an older rig: empty lock)' })"
        }
        if (-not $said) { Write-Host "[$($R.Name)] waiting for the game-run lock $path ($owner)"; $said = $true }
        Start-Sleep -Seconds ([Math]::Max(1, [Math]::Min($retrySec, $waitSec - [int]$waited.Elapsed.TotalSeconds)))
    }
}
# Stale = names a process that is gone, or one started after the lock was (its pid was reused).
function Test-RigLockStale([string]$owner) {
    $m = [regex]::Match($owner, 'pid=(\d+).*started=(\S+)')
    if (-not $m.Success) { return $false }   # empty or foreign: treat as live
    $p = Get-Process -Id ([int]$m.Groups[1].Value) -ErrorAction SilentlyContinue
    if (-not $p) { return $true }
    try {
        $taken = [DateTime]::Parse($m.Groups[2].Value, $null, [Globalization.DateTimeStyles]::RoundtripKind).ToUniversalTime()
        return $p.StartTime.ToUniversalTime() -gt $taken.AddSeconds(1)
    } catch { return $false }
}
function Exit-RigLock {
    if (-not $R.LockOwned) { return }
    $owner = try { [IO.File]::ReadAllText($R.Lock) } catch { "" }
    if ($owner -eq $R.LockId) { Remove-Item $R.Lock -Force -ErrorAction SilentlyContinue }
    $R.LockOwned = $false
}

Export-ModuleMember -Function Start-Rig, Get-RigSeconds, Say, Verdict, Add-RigCopy, Remove-RigCopy, Get-RigCopyPatterns,
    Add-RigLog, Get-RigProblems, Assert-RigHealthy, Pause-Rig, Until, Send-Pad, Complete-Rig, LogMatch,
    Set-RigInfo, Start-RigGame, Get-RigDraws, Get-RigScreen, Wait-RigMainMenu, Save-RigShot, Stop-RigGame
