# E2E for the 2026-12-14 crash guards (shared/runtime/guard_patches.cpp sites 7 and 8, shared/runtime/script_stack_guard.cpp's pops).
# Three runs of the Play a Friend rig (scripts/e2e/coop_friend_versus.ps1 -OneVsOne), each must start and play
# its match with no fatal and no desync:
#   1. nothing injected: no "[null-guard] site 7/8" line and no "[script-guard]" line (the checks pass healthy
#      objects: Versus team select's front-end service, every allocator of the allocation walk, script values);
#   2. NHL_TEST_GUARD_SITE=7: Versus team select takes the guard's path (its service treated as having no +32,
#      answered false) and the match still starts;
#   3. NHL_TEST_GUARD_SITE=8:<n>: the n-th allocator asked in the allocation walk answers no block; the walk asks
#      the next allocator and the game goes on.
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\guard_sites_e2e.ps1 -Out <dir> [-GameRoot <game>] [-Exe <path>]
# Writes <Out>\results.txt (RESULT PASS/FAIL) and each run's rig folder.
param(
    [Parameter(Mandatory = $true)][string]$Out,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [string]$GameRoot = "",
    [int]$AllocPass = 5000
)
$ErrorActionPreference = "Stop"
New-Item -ItemType Directory -Force $Out | Out-Null
$results = Join-Path $Out "results.txt"
Set-Content $results ("guard_sites_e2e {0:s} exe {1}" -f (Get-Date), $Exe)
function Say([string]$s) { Write-Host "[guard-sites-e2e] $s"; Add-Content $results $s }
$ok = @()
function Check([string]$what, $pass) { $script:ok += [bool]$pass; Say ("{0} {1}" -f $(if ($pass) { "PASS" } else { "FAIL" }), $what) }
function WaitExit { for ($i = 0; $i -lt 30 -and (Get-Process nhllegacy -ErrorAction SilentlyContinue); $i++) { Start-Sleep 1 } }

function Run([string]$name, [string]$site) {
    WaitExit
    if ($site) { $env:NHL_TEST_GUARD_SITE = $site } else { Remove-Item Env:NHL_TEST_GUARD_SITE -ErrorAction SilentlyContinue }
    $dir = Join-Path $Out $name
    $a = @{ Out = $dir; OneVsOne = $true; Exe = $Exe }
    if ($GameRoot) { $a.GameRoot = $GameRoot }
    try { & (Join-Path $PSScriptRoot "coop_friend_versus.ps1") @a *> $null } catch { Say "rig error: $_" }
    $text = (Get-ChildItem $dir -Filter "p*.log" -ErrorAction SilentlyContinue | ForEach-Object { Get-Content $_.FullName -Raw }) -join "`n"
    $summary = Get-Content (Join-Path $dir "summary.txt") -Raw -ErrorAction SilentlyContinue
    return @{ Text = $text; Summary = [string]$summary }
}

try {
    $r = Run "1-clean" ""
    Check "clean: no site 7 line" ($r.Text -notmatch "\[null-guard\] site 7 ")
    Check "clean: no site 8 line" ($r.Text -notmatch "\[null-guard\] site 8 ")
    Check "clean: no script-guard line" ($r.Text -notmatch "\[script-guard\]")
    Check "clean: no fatal" ($r.Text -notmatch "\[FATAL\]")
    Check "clean: match started and played (rig RESULT PASS)" ($r.Summary -match "RESULT PASS")

    $r = Run "2-site7" "7"
    Check "site 7: Versus team select took the guard's path" ($r.Text -match "\[null-guard\] site 7 at 82A2FA74: .*test armed")
    Check "site 7: no fatal" ($r.Text -notmatch "\[FATAL\]")
    Check "site 7: match started and played (rig RESULT PASS)" ($r.Summary -match "RESULT PASS")

    $r = Run "3-site8" ("8:{0}" -f $AllocPass)
    Check "site 8: an allocator was skipped" ($r.Text -match "\[null-guard\] site 8 at 827138[0-9A-F]{2}|\[null-guard\] site 8 at 827137[0-9A-F]{2}")
    Check "site 8: no fatal" ($r.Text -notmatch "\[FATAL\]")
    Check "site 8: match started and played (rig RESULT PASS)" ($r.Summary -match "RESULT PASS")
} finally {
    Remove-Item Env:NHL_TEST_GUARD_SITE -ErrorAction SilentlyContinue
}
$pass = $ok.Count -gt 0 -and -not ($ok -contains $false)
Say ("RESULT {0}" -f $(if ($pass) { "PASS" } else { "FAIL" }))
