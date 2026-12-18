# Freeze report rig (shared/diagnostics/hang_watchdog.cpp): an offline Play Now game (bench_playnow.ps1 -Classic)
# whose render thread sleeps 20 s (NHL_HANG_TEST) once play has run -After seconds. Passes when:
#   - a new logs\crash_<time>_hang.txt (next to the exe) is a "RinkSide freeze report";
#   - one of its thread stacks names sub_83665BC0 (the indicator update the test sleeps in);
#   - the game log has the "[hang] wrote" line and "[hang] game frames again" once the sleep ends.
# The report is copied to out\bench\hang-test\ (the repeatable artifact).
#
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\hang_report_test.ps1 -GameRoot <game> [-Exe <path>] [-After 20]
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [string]$Exe = "out\build\win-amd64-vk-opt\nhllegacy.exe",
    [int]$After = 20
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$exePath = if ([IO.Path]::IsPathRooted($Exe)) { $Exe } else { Join-Path $repo $Exe }
$logs = Join-Path (Split-Path $exePath) "logs"
$before = @(Get-ChildItem $logs -Filter "crash_*_hang.txt" -ErrorAction SilentlyContinue | ForEach-Object { $_.Name })

& powershell -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot "bench_playnow.ps1") -GameRoot $GameRoot -Exe $exePath -Classic `
    -Tag "hang-test" -Env "NHL_HANG_TEST=$After"
$run = Join-Path $repo "out\bench\hang-test"
$gameLog = Get-Content (Join-Path $run "bench.log") -Raw

$fails = @()
$new = @(Get-ChildItem $logs -Filter "crash_*_hang.txt" -ErrorAction SilentlyContinue |
         Where-Object { $before -notcontains $_.Name } | Sort-Object LastWriteTime)
if (-not $new) {
    $fails += "no new crash_*_hang.txt in $logs"
} else {
    $report = $new[-1]
    Copy-Item $report.FullName $run
    $text = Get-Content $report.FullName -Raw
    if ($text -notmatch "^RinkSide freeze report") { $fails += "$($report.Name) is not a freeze report" }
    if ($text -notmatch "sub_83665BC0") { $fails += "no thread stack names sub_83665BC0 (the stalled render thread)" }
    Write-Host "[hang-test] report: $(Join-Path $run $report.Name)"
}
if ($gameLog -notmatch "\[hang\] wrote crash_") { $fails += "the log has no [hang] wrote line" }
if ($gameLog -notmatch "\[hang\] game frames again") { $fails += "the log never saw frames come back" }

if ($fails) {
    $fails | ForEach-Object { Write-Host "[hang-test] FAIL: $_" }
    exit 1
}
Write-Host "[hang-test] PASS"
