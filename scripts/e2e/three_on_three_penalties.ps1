# EASHL 3 on 3 penalties from beginning to end, on three copies of one lobby session (scripts\e2e\three_humans.ps1
# -Format 3: Player1 LD and Player2 LW against Player3 C, CPUs in the open positions). Minors are called at
# the stoppages (NHL_3V3_TEST_PENALTIES, one a stoppage, offline/gameplay/overtime.cpp) and last -PenaltySeconds of game
# clock, so they overlap: the default order 1010110 plays 3 on 2, 2 on 2 (the power-play team's penalty),
# 2 on 1, 1 on 1, 1 on 0, a stacked penalty at 0 and 0 on 0, then every penalty ends. NHL_3V3_TRACE logs the
# ice and the box, and tools\analysis\penalty_check.py checks every copy: one skater off per penalty and back per
# penalty over, full strength at every puck drop with nobody boxed on the ice, a skater back on the ice
# within 3 s of his penalty ending, nobody short in live play, the same penalties on every copy.
#
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\three_on_three_penalties.ps1 -Out <dir> -GameRoot <game>
#   -Penalties <digits>   teams to penalize, 0 home 1 away (default 1010110); <team>:<n> penalizes roster skater n
#                         (Players 1 and 2's team: Player1 LD 12 or RD 13, Player2 LW 0, a CPU C 1; Player3's: his
#                         C 1, CPUs LD 12, RD 13; which team is home differs: see the "[lineup] first faceoff"
#                         lines), g<team> is a power-play goal by that team in live play (the other team's
#                         shortest penalty ends; nothing at even strength), e.g. "0:1 1:1 g0 1:12 1:0 g1"
#   -PenaltySeconds <n>   game-clock length of each (default 3000; 3 on 3 games run 3-minute periods, so the
#                         clock is fast and 3000 lasts a few minutes of play)
#   -Roster <n>           call them on that roster skater only (LD 12: Player1, the home team's CPU LD)
#   -PlaySeconds <n>      seconds of play (default 2100)
#   -Delayed              call them in live play (NHL_3V3_TEST_DELAYED): the game signals a delayed penalty
#                         and boxes it at its whistle, as in a match; one at most every -Gap box-clock ticks
#   -Gap <n>              with -Delayed (default 900, about 30 s of play)
#   -Private              the session is Private and Players 2 and 3 are invited (three_humans.ps1 -Private)
#   -P1RD, -P3Left        Player1 plays RD; Player3 plays C on Players 1 and 2's team (three_humans.ps1)
# The check also finds the humans' players (their first-faceoff lineup lines): every faceoff must line up
# each one who is not boxed, near the dot.
#   -Exe, -Lock, -Budget  as three_humans.ps1
# <Out>\penalties.txt holds the check of penalty_p1..3.log (each copy's whole log); <Out>\summary.txt ends
# with its PASS/FAIL.
param(
    [Parameter(Mandatory = $true)][string]$Out,
    [string]$GameRoot = "",
    [string]$Exe = "out\build\win-amd64-vk-opt\nhllegacy.exe",
    [string]$Lock = "D:\rinkside-wt\game-run.lock",
    [string]$Penalties = "1010110",
    [int]$PenaltySeconds = 3000,
    [int]$Roster = -1,
    [int]$PlaySeconds = 2100,
    [int]$Budget = 2700,
    [switch]$Delayed,
    [int]$Gap = 900,
    [switch]$Private,
    [switch]$P1RD,
    [switch]$P3Left
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$env:NHL_3V3_TRACE = "1"
$env:NHL_3V3_TEST_PENALTIES = $Penalties
$env:NHL_3V3_TEST_GAP = $(if ($Delayed) { "$Gap" } else { "0" })
$env:NHL_3V3_TEST_DELAYED = $(if ($Delayed) { "1" } else { "0" })
$env:NHL_3V3_TEST_SECONDS = "$PenaltySeconds"
if ($Roster -ge 0) { $env:NHL_3V3_TEST_ROSTER = "$Roster" } else { Remove-Item Env:NHL_3V3_TEST_ROSTER -ErrorAction SilentlyContinue }
# A long match rotates the game's log (nhllegacy_pN.1.log, .2.log ... older first at the highest number);
# three_humans.ps1 clears and copies only the current one.
$ol = Join-Path $repo "out\online-local"
foreach ($n in 1..3) { Remove-Item (Join-Path $ol "p$n\nhllegacy_p$n.*.log") -ErrorAction SilentlyContinue }
$humans = @{ Out = $Out; Exe = $Exe; Format = "3"; Lock = $Lock; PlaySeconds = $PlaySeconds; Budget = $Budget; Private = $Private
    P1RD = $P1RD; P3Left = $P3Left }
if ($Private) { $humans.PrivateDowns = 4 }   # Private Session: the create screen's row 4
if ($GameRoot) { $humans.GameRoot = $GameRoot }
& (Join-Path $PSScriptRoot "three_humans.ps1") @humans
$logs = @(foreach ($n in 1..3) {
    $whole = Join-Path $Out "penalty_p$n.log"
    $parts = @(Get-ChildItem (Join-Path $ol "p$n") -Filter "nhllegacy_p$n.*.log" -ErrorAction SilentlyContinue |
        Sort-Object { [int]($_.Name -replace '^.*\.(\d+)\.log$', '$1') } -Descending | ForEach-Object { $_.FullName })
    $parts += Join-Path $Out "nhllegacy_p$n.log"
    Get-Content $parts | Set-Content $whole
    $whole
})
$check = Join-Path $Out "penalties.txt"
py (Join-Path $repo "tools\analysis\penalty_check.py") @logs | Set-Content $check
$pass = (Get-Content $check | Select-Object -Last 1) -eq "result: PASS"
Add-Content -Path (Join-Path $Out "summary.txt") -Value ("{0} penalties (penalties.txt): {1}" -f $(if ($pass) { "PASS" } else { "FAIL" }), ((Get-Content $check | Select-Object -First 3) -join " | "))
Get-Content $check
if (-not $pass) { exit 1 }
