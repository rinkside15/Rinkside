# E2E for the faceoff height-scale fix (online/client/diagnostics/c1_capture.cpp CanonicalScales; prod game 5119,
# 2026-11-27: byte-identical C1 archives, then three wingers placed x1.0411 / x1.0273 out from the dot
# on one copy, the copies split). Four runs of scripts\e2e\three_humans.ps1 (three light copies, EASHL):
#   1. inject, fix off: Player2's first on-ice skater gets scale 1.25 before the opening placement
#      (NHL_TEST_FACEOFF_SCALE via NHL_TEST_P2_ENV), NHL_FACEOFF_SCALE=0: Player2's placement hash must
#      differ from Player1's (the prod split, on demand);
#   2. inject, fix on: the same skew, and Player2 must log the correction ("kind=scale ... set from
#      height"), every copy the same placement hash, three_humans PASS (tick-for-tick digests);
#   3. natural, fix off: -OnlyP1Skips (Player1 skips the pre-game story, the others watch it: copies leave
#      the presentation at different records, as in prod); the placement hashes are reported;
#   4. natural, fix on: the same, every copy the same placement hash and three_humans PASS;
#   5. height, agreement off: Player2 takes object 1's height as scale 1.0959 (80/73) (NHL_TEST_FACEOFF_HEIGHT, as
#      prod games 6245/6247 on 2026-12-05 disagreed on one human's height), NHL_C1_AGREE=0: Player2's
#      placement hash must differ;
#   6. height, agreement on: the same skew, the copies use the relay's first checkpoint's scales: one
#      copy logs "height scales differed", every copy the same placement hash and three_humans PASS.
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\faceoff_scale_e2e.ps1 -Out <dir> -GameRoot <game> [-Exe <path>]
# Writes <Out>\results.txt (per-check PASS/FAIL, RESULT) and each run's three_humans folder.
#
# Ways this can fail, written before the script (AGENTS.md): a run never reaches the opening faceoff (the
# rig's own verdicts; FAIL, the hash lines are missing); the hook does not run on the relay path (no
# "[faceoff-state] kind=hash"; FAIL); the injection hits a goalie or nothing (no "test: object" line;
# FAIL); run 1 does not split (the skew does not reach placement: FAIL, the fix is then unproven).
param(
    [Parameter(Mandatory = $true)][string]$Out,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [int[]]$Runs = @(1, 2, 3, 4, 5, 6)
)
$ErrorActionPreference = "Stop"
New-Item -ItemType Directory -Force $Out | Out-Null
$results = Join-Path $Out "results.txt"
Set-Content $results ("faceoff_scale_e2e {0:s} exe {1}" -f (Get-Date), $Exe)
$ok = @()
function Say([string]$s) { Write-Host "[faceoff-scale-e2e] $s"; Add-Content $results $s }
function Check([string]$what, $pass) { $script:ok += [bool]$pass; Say ("{0} {1}" -f $(if ($pass) { "PASS" } else { "FAIL" }), $what) }
# The first placement hash each copy logged: @{ 1 = "<fnv>", ... }
function Hashes([string]$dir) {
    $h = @{}
    foreach ($n in 1..3) {
        $log = Join-Path $dir "nhllegacy_p$n.log"
        $m = if (Test-Path $log) { Select-String -Path $log -Pattern '\[faceoff-state\] kind=hash R=\d+ fnv1a=([0-9a-f]+)' | Select-Object -First 1 } else { $null }
        $h[$n] = if ($m) { $m.Matches[0].Groups[1].Value } else { "" }
    }
    return $h
}
function Run([int]$n, [string]$name, [bool]$inject, [bool]$fix, [bool]$onlyP1Skips, [string]$p2env = "", [bool]$agree = $true) {
    $dir = Join-Path $Out "$n-$name"
    if ($inject) { $p2env = "NHL_TEST_FACEOFF_SCALE=1.25" }
    [Environment]::SetEnvironmentVariable("NHL_TEST_P2_ENV", $(if ($p2env) { $p2env } else { $null }))
    if ($fix) { Remove-Item Env:NHL_FACEOFF_SCALE -ErrorAction SilentlyContinue } else { $env:NHL_FACEOFF_SCALE = "0" }
    if ($agree) { Remove-Item Env:NHL_C1_AGREE -ErrorAction SilentlyContinue } else { $env:NHL_C1_AGREE = "0" }
    $rigArgs = @{ Out = $dir; Exe = $Exe; GameRoot = $GameRoot; Lock = ""; PlaySeconds = 30 }
    if ($onlyP1Skips) { $rigArgs.OnlyP1Skips = $true }
    & (Join-Path $PSScriptRoot "three_humans.ps1") @rigArgs *> (Join-Path $Out "$n-$name.console.txt")
    $summary = Get-Content (Join-Path $dir "summary.txt") -Raw -ErrorAction SilentlyContinue
    $h = Hashes $dir
    Say ("run {0} {1}: placement hashes p1 {2} p2 {3} p3 {4}; three_humans {5}" -f $n, $name, $h[1], $h[2], $h[3],
        $(if ($summary -match 'result: PASS') { "PASS" } else { "FAIL" }))
    $logs = (1..3 | ForEach-Object { Get-Content (Join-Path $dir "nhllegacy_p$_.log") -Raw -ErrorAction SilentlyContinue }) -join "`n"
    return @{ Dir = $dir; Hashes = $h; Pass = ($summary -match 'result: PASS'); P2 = (Get-Content (Join-Path $dir "nhllegacy_p2.log") -Raw -ErrorAction SilentlyContinue); All = $logs }
}
try {
    if ($Runs -contains 1) {
        $r = Run 1 "inject-fix-off" $true $false $false
        Check "1: Player2 skewed a skater's scale" ($r.P2 -match '\[faceoff-state\] test: object \d+ scale set to 1\.2500')
        Check "1: every copy logged its placement" (($r.Hashes.Values | Where-Object { $_ }).Count -eq 3)
        Check "1: fix off, Player2 placed differently (the prod split)" ($r.Hashes[2] -and $r.Hashes[1] -and $r.Hashes[2] -ne $r.Hashes[1])
    }
    if ($Runs -contains 2) {
        $r = Run 2 "inject-fix-on" $true $true $false
        Check "2: Player2 skewed a skater's scale" ($r.P2 -match '\[faceoff-state\] test: object \d+ scale set to 1\.2500')
        Check "2: Player2 set it back from his height" ($r.P2 -match '\[faceoff-state\] kind=scale R=\d+ set from height: 0:\d+ 1\.2500->')
        Check "2: every copy the same placement" ($r.Hashes[1] -and $r.Hashes[1] -eq $r.Hashes[2] -and $r.Hashes[1] -eq $r.Hashes[3])
        Check "2: copies tick for tick identical (three_humans PASS)" $r.Pass
    }
    if ($Runs -contains 3) {
        $r = Run 3 "natural-fix-off" $false $false $true
        Say ("3: natural split without the fix: {0}" -f $(if ($r.Hashes[1] -ne $r.Hashes[2] -or $r.Hashes[1] -ne $r.Hashes[3]) { "yes" } else { "no (intermittent in prod)" }))
    }
    if ($Runs -contains 4) {
        $r = Run 4 "natural-fix-on" $false $true $true
        Check "4: every copy the same placement" ($r.Hashes[1] -and $r.Hashes[1] -eq $r.Hashes[2] -and $r.Hashes[1] -eq $r.Hashes[3])
        Check "4: copies tick for tick identical (three_humans PASS)" $r.Pass
    }
    if ($Runs -contains 5) {
        $r = Run 5 "height-agree-off" $false $true $false "NHL_TEST_FACEOFF_HEIGHT=1:1.0959" $false
        Check "5: Player2 took object 1's height as 1.0959" ($r.P2 -match '\[faceoff-state\] kind=height X=\d+ scales from height:.* 1:1.0959')
        Check "5: agreement off, Player2 placed differently" ($r.Hashes[2] -and $r.Hashes[1] -and $r.Hashes[2] -ne $r.Hashes[1])
    }
    if ($Runs -contains 6) {
        $r = Run 6 "height-agree-on" $false $true $false "NHL_TEST_FACEOFF_HEIGHT=1:1.0959" $true
        Check "6: a copy used the first copy's height scales" ($r.All -match 'height scales differed from the first copy''s, using its: 1:')
        Check "6: every copy the same placement" ($r.Hashes[1] -and $r.Hashes[1] -eq $r.Hashes[2] -and $r.Hashes[1] -eq $r.Hashes[3])
        Check "6: copies tick for tick identical (three_humans PASS)" $r.Pass
    }
}
finally {
    [Environment]::SetEnvironmentVariable("NHL_TEST_P2_ENV", $null)
    Remove-Item Env:NHL_FACEOFF_SCALE -ErrorAction SilentlyContinue
    Remove-Item Env:NHL_C1_AGREE -ErrorAction SilentlyContinue
    Say ("RESULT {0}" -f $(if ($ok.Count -gt 0 -and -not ($ok -contains $false)) { "PASS" } else { "FAIL" }))
}
