# Determinism check (documentation/workflows/rig-test-plan.md item 4.1): plays the same seeded
# offline Play Now match twice on one build and compares the two copies' per-tick state digests
# (NHL_PROBE, tools/analysis/digest_compare.py). Lockstep online play needs every copy to compute the same
# match from the same inputs; a build where one PC alone cannot repeat a match will desync online,
# and this finds it in minutes, offline, without servers, and names the first tick and state group
# (puck, home, away, goalies, state) that differ.
#
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\determinism_check.ps1 [-Seed 1] [-Seconds 30]
#     -Exe <path>      build (default: the dev build out\build\win-amd64-vk-ffx\nhllegacy.exe)
#     -GameRoot <dir>  game files (default %USERPROFILE%\Downloads\RinksideGameFile\game)
#     -Profile <dir>   profile template (default out\menu-latency\profile-template)
#     -Seed <n>        match seed (NHL_DET_RNGSEED / NHL_DEV_BENCHSEED, default 1)
#     -Seconds <n>     seconds of live play per run after the opening faceoff (default 30)
#     -Out <dir>       run folder (default out\determinism\s<seed>-<time>)
#     -Env2 <k=v;...>  extra environment for run 2 only: proves a render-only setting does not change
#                      the match (e.g. -Env2 "NHL_PERF_HIDE=all;NHL_CROWD=2", shared/performance/perf_mode.cpp)
#
# Same switches as scripts\e2e\bench_playnow.ps1's fast path: NHL_DET_TICKCLOCK, NHL_DET_RNGSEED,
# NHL_DEV_BENCHSEED, NHL_DET_CAMGATE, NHL_PROBE; the intro is skipped with presses on fixed A ticks
# (dev pad "tick"), so both runs see the same input on the same game state; no press in live play.
#
# Artifacts: run-1\ and run-2\ (game.log, probe_digest_<pid>.csv, shots), compare.txt (the
# digest_compare.py report), summary.txt, result.json.
#
# Ways this check can fail, listed before it was written (AGENTS.md):
#   1  the two runs differ: FAIL "digests differ", the first differing tick and groups quoted
#   2  a run crashes / hangs / freezes on the way: the Rig.psm1 watchdogs fail it
#   3  a run never gets to live play (menu walk failed): FAIL with a screenshot; a run that never
#      left the boot is a setup failure (exit 2)
#   4  too few common ticks to judge (one run short, the probe off in this build): FAIL "only N
#      common ticks", never a pass on nothing
#   5  a press arrives at a wall-clock moment inside the match: none is sent after the intro ticks
#   6  the pipeline cache differs between runs (first run compiles, second does not): shared cache,
#      warmed by run 1; timing must not change the sim, and if it does that is the bug to find
#   7  the background window is throttled: does not change the sim (tick clock), only the speed
param(
    [string]$GameRoot = "",
    [string]$Exe = "",
    [string]$Profile = "",
    [int]$Seed = 1,
    [int]$Seconds = 30,
    [string]$Out = "",
    [string]$Env2 = "",
    [int]$Budget = 900
)
if (-not $env:NHL_MUTE) { $env:NHL_MUTE = "1" }   # test copies stay silent (NHL_MUTE=0 to hear them)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
Import-Module (Join-Path $PSScriptRoot "rig\Rig.psm1") -Force -DisableNameChecking
function Full([string]$p) { if (-not $p) { return "" }; if ([IO.Path]::IsPathRooted($p)) { $p } else { Join-Path $repo $p } }
if (-not $Exe) { $Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe" }
$Exe = Full $Exe
if (-not $GameRoot) { $GameRoot = Join-Path $env:USERPROFILE "Downloads\RinksideGameFile\game" }
if (-not $Profile) { $Profile = "out\menu-latency\profile-template" }
$Profile = Full $Profile
if (-not $Out) { $Out = "out\determinism\s{0}-{1}" -f $Seed, (Get-Date -Format "yyyyMMdd-HHmmss") }
$Out = Full $Out
$minTicks = [int]($Seconds * 30 * 0.8)

$game = $null
Start-Rig -Name determinism -Out $Out -Exe $Exe -Budget $Budget -Seed "$Seed" -OnStuck {
    if ($game) { $null = Save-RigShot $game "stuck" }
}
$reachedMenu = $false
function Play([int]$n) {
    $vars = @{ NHL_PROBE = "1"; NHL_DET_TICKCLOCK = "1"; NHL_DET_RNGSEED = "$Seed"; NHL_DEV_BENCHSEED = "$Seed"; NHL_DET_CAMGATE = "1" }
    if ($n -eq 2 -and $Env2) {
        foreach ($kv in $Env2 -split ';') { $k, $v = $kv -split '=', 2; if ($k) { $vars[$k.Trim()] = "$v" } }
    }
    $script:game = Start-RigGame -Exe $Exe -GameRoot $GameRoot -Dir (Join-Path $Out "run-$n") -Profile $Profile -Name "run$n" `
        -Cache (Join-Path $Out "cache") -Env $vars
    $log = $game.Log
    Wait-RigMainMenu $game 240
    $script:reachedMenu = $true
    # Play, Play Now, teams, jerseys, Advance to Gameplay: each takes A when it is ready.
    $t = @{ next = 0 }
    Until "run $n match loading" 150 {
        if (LogMatch $log "tick clock re-based") { return $true }
        if ((Get-RigSeconds) -ge $t.next) { Send-Pad $game.Pad @("A"); $t.next = (Get-RigSeconds) + 1.5 }
        $false
    }
    $t = @{ next = 0 }
    Until "run $n past the lineups" 150 {
        if (LogMatch $log "runs from the first A tick") { return $true }
        if ((Get-RigSeconds) -ge $t.next) { Send-Pad $game.Pad @("START"); $t.next = (Get-RigSeconds) + 1.5 }
        $false
    }
    Send-Pad $game.Pad @("tick 90 A", "tick 135 A", "tick 180 A")
    $dir = Split-Path $game.Pad
    Until "run $n live play" 150 {
        $f = Get-ChildItem $dir -Filter "probe_digest_*.csv" -ErrorAction SilentlyContinue | Select-Object -First 1
        $f -and (@(Get-Content $f.FullName -Tail 2)[0] -match ",1$")
    }
    $null = Save-RigShot $game "live"
    Pause-Rig $Seconds
    $null = Save-RigShot $game "end"
    Stop-RigGame $game
    Start-Sleep -Milliseconds 500
    $csv = Get-ChildItem $dir -Filter "probe_digest_*.csv" | Select-Object -First 1
    Verdict "run $n reached live play and wrote digests" ([bool]$csv)
    $csv.FullName
}

$failure = ""
try {
    $a = Play 1
    $b = Play 2
    $py = (Get-Command py -ErrorAction SilentlyContinue).Source
    if (-not $py) { $py = (Get-Command python -ErrorAction Stop).Source }
    $cmp = Join-Path $Out "compare.txt"
    $p = Start-Process $py -ArgumentList "`"$(Join-Path $repo 'tools\analysis\digest_compare.py')`" `"$a`" `"$b`"" -Wait -PassThru -NoNewWindow `
        -RedirectStandardOutput $cmp -RedirectStandardError (Join-Path $Out "compare-stderr.txt")
    $text = Get-Content -Raw $cmp
    $common = [int]([regex]::Match($text, 'common ticks: (\d+)').Groups[1].Value)
    Say ((($text -split "`r?`n") | Select-Object -First 4) -join " | ")
    Verdict "enough common ticks to judge (>= $minTicks)" ($common -ge $minTicks) "$common common ticks"
    # Any group differing counts, not only the full hash (a column can differ alone).
    $same = ($text -match 'full hash: identical on every common tick') -and ($text -notmatch 'first differs at')
    $first = ([regex]::Match($text, 'first differing tick: [^\r\n]*')).Value
    $groups = (@([regex]::Matches($text, '(?m)^\s+\w+\s+first differs at [^\r\n]*') | ForEach-Object { $_.Value.Trim() }) -join '; ')
    Verdict "same seed, same match (digests identical)" $same $(if ($same) { "" } else { "$first; $groups" })
    Set-RigInfo "artifacts" @("compare.txt", "run-1/game.log", "run-2/game.log")
    $env2Arg = if ($Env2) { ' -Env2 "' + $Env2 + '"' } else { "" }
    Set-RigInfo "repro" ("powershell -ExecutionPolicy Bypass -File scripts\e2e\determinism_check.ps1 -Seed $Seed -Seconds $Seconds -Exe `"$Exe`"" + $env2Arg)
} catch {
    $failure = $_.Exception.Message
} finally {
    if ($game) { Stop-RigGame $game }
}
Set-RigInfo "scenario" "determinism"
$setup = $failure -and -not $reachedMenu -and $failure -match '^(no .* after \d+ s|build not found|game files not found|profile template not found|game-run lock)'
$code = if ($failure -and $setup) { Complete-Rig -Failure $failure -Setup } elseif ($failure) { Complete-Rig -Failure $failure } else { Complete-Rig }
exit $code
