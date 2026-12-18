# E2E for shared/runtime/null_guards.cpp (0.29.1 crash reports: null call at 0x82A2FA88 in Versus team select;
# run 3 also covers the team-for-side native and its setter, sub_82AB7010 / sub_82AB7250).
# Two runs of the Play a Friend rig (scripts/e2e/coop_friend_versus.ps1 -OneVsOne), each with the front-end
# service slot emptied when Versus team select first asks for it (NHL_TEST_NULL_SERVICE=1):
#   1. guard off (NHL_SERVICE_GUARD=0): must end like the reports - "[FATAL] Call to invalid or unregistered
#      function at guest address 0x00000000", stack sub_82A2F470 < sub_82A35DF0 - with the null service in r30;
#   2. guard on: the service is made again, the match starts and plays with no desync.
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\null_guards_e2e.ps1 -Out <dir> [-GameRoot <game>] [-Exe <path>]
# Writes <Out>\results.txt (RESULT PASS/FAIL), each run's rig folder and the crash report of run 1.
param(
    [Parameter(Mandatory = $true)][string]$Out,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [string]$GameRoot = ""
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
New-Item -ItemType Directory -Force $Out | Out-Null
$results = Join-Path $Out "results.txt"
Set-Content $results ("null_guards_e2e {0:s} exe {1}" -f (Get-Date), $Exe)
function Say([string]$s) { Write-Host "[null-guards-e2e] $s"; Add-Content $results $s }
$ok = @()
function Check([string]$what, $pass) { $script:ok += [bool]$pass; Say ("{0} {1}" -f $(if ($pass) { "PASS" } else { "FAIL" }), $what) }
$logs = Join-Path (Split-Path (Join-Path $repo $Exe)) "logs"
function WaitExit { for ($i = 0; $i -lt 30 -and (Get-Process nhllegacy -ErrorAction SilentlyContinue); $i++) { Start-Sleep 1 } }

$env:NHL_TEST_NULL_SERVICE = "1"
try {
    # 1. guard off: the reports' crash.
    WaitExit
    $since = Get-Date
    $env:NHL_SERVICE_GUARD = "0"
    $args1 = @{ Out = (Join-Path $Out "1-guard-off"); OneVsOne = $true; Exe = $Exe }
    if ($GameRoot) { $args1.GameRoot = $GameRoot }
    & (Join-Path $PSScriptRoot "coop_friend_versus.ps1") @args1 *> $null
    $text = (Get-ChildItem (Join-Path $Out "1-guard-off") -Filter "p*.log" | ForEach-Object { Get-Content $_.FullName -Raw }) -join "`n"
    Check "guard off: the slot was emptied at Versus team select" ($text -match "\[null-guard\] test: the front-end service slot emptied \(asked from 82A2F4")
    Check "guard off: the null call of the reports" ($text -match "\[FATAL\] Call to invalid or unregistered function at guest address 0x00000000")
    $report = Get-ChildItem $logs -Filter "crash_*.txt" -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -ge $since } | Sort-Object LastWriteTime | Select-Object -Last 1
    if ($report) { Copy-Item $report.FullName (Join-Path $Out "1-crash-report.txt") -Force }
    $body = if ($report) { Get-Content $report.FullName -Raw } else { "" }
    Check "guard off: crash report's guest registers: target 00000000, the service (r30) null" ($body -match "last_indirect_target 00000000[\s\S]*r30 00000000")
    Check "guard off: crash report stack in sub_82A2F470 < sub_82A35DF0" ($body -match "sub_82A2F470\+[\s\S]*sub_82A35DF0\+")

    # 2. guard on.
    WaitExit
    Remove-Item Env:NHL_SERVICE_GUARD -ErrorAction SilentlyContinue
    $args2 = @{ Out = (Join-Path $Out "2-guard-on"); OneVsOne = $true; Exe = $Exe }
    if ($GameRoot) { $args2.GameRoot = $GameRoot }
    & (Join-Path $PSScriptRoot "coop_friend_versus.ps1") @args2 *> $null
    $text = (Get-ChildItem (Join-Path $Out "2-guard-on") -Filter "p*.log" | ForEach-Object { Get-Content $_.FullName -Raw }) -join "`n"
    $summary = Get-Content (Join-Path $Out "2-guard-on\summary.txt") -Raw -ErrorAction SilentlyContinue
    Check "guard on: the slot was emptied" ($text -match "\[null-guard\] test: the front-end service slot emptied")
    Check "guard on: the service was made again" ($text -match "\[null-guard\] the front-end service \(u32\[0x83B6DD58\]\) was null when 82A2F4[0-9A-F]{2} asked; made again: 83C18DFC")
    Check "guard on: no fatal" ($text -notmatch "\[FATAL\]")
    Check "guard on: the Play a Friend match started and played (rig RESULT PASS)" ($summary -match "RESULT PASS")

    # 3. 0.30.0 reports (2026-11-23): the team-for-side native's source emptied once (sub_82AB7010, GM Connected
    #    draft crash); the guarded list walk (sub_827992A8) runs for every list the game walks.
    WaitExit
    Remove-Item Env:NHL_TEST_NULL_SERVICE -ErrorAction SilentlyContinue
    $env:NHL_TEST_NULL_TEAM_SOURCE = "1"
    $env:NHL_TEST_NULL_TEAM_SETTER = "1"  # 2026-11-28 review: its setter sibling, sub_82AB7250
    $args3 = @{ Out = (Join-Path $Out "3-team-source"); OneVsOne = $true; Exe = $Exe }
    if ($GameRoot) { $args3.GameRoot = $GameRoot }
    & (Join-Path $PSScriptRoot "coop_friend_versus.ps1") @args3 *> $null
    $text = (Get-ChildItem (Join-Path $Out "3-team-source") -Filter "p*.log" | ForEach-Object { Get-Content $_.FullName -Raw }) -join "`n"
    $summary = Get-Content (Join-Path $Out "3-team-source\summary.txt") -Raw -ErrorAction SilentlyContinue
    Check "team source: the native met no team source and answered 7777" ($text -match "\[null-guard\] team-for-side native \(side \d+, from [0-9A-F]{8}\): no team source 00000000 \(test\); answered 7777")
    Check "team setter: reached in these menus" ($text -match "\[null-guard\] team-for-side setter first called")
    Check "team setter: met no team source and did not call it" ($text -match "\[null-guard\] team-for-side setter \(side -?\d+, team -?\d+, from [0-9A-F]{8}\): no team source 00000000 \(test\); not told")
    Check "list guard: walked the game's lists" ($text -match "\[null-guard\] list last-element guard first walked a list")
    Check "team source + list guard: no fatal" ($text -notmatch "\[FATAL\]")
    Check "team source + list guard: the match started and played (rig RESULT PASS)" ($summary -match "RESULT PASS")
}
finally {
    Remove-Item Env:NHL_TEST_NULL_SERVICE, Env:NHL_SERVICE_GUARD, Env:NHL_TEST_NULL_TEAM_SOURCE, Env:NHL_TEST_NULL_TEAM_SETTER -ErrorAction SilentlyContinue
    Say ("RESULT {0}" -f $(if ($ok.Count -eq 14 -and -not ($ok -contains $false)) { "PASS" } else { "FAIL" }))
}
