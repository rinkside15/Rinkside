# E2E: equipment composites (goalie pads, gloves, sticks, helmets) read back at
# 1080p (1.5x) must have no pixel-parity pattern (720p run as a control).
#
# Bug it guards: at 1080p the 1x readback of the scaled resolve buffer read the
# wrong storage positions, so every odd-X / even-Y texel of each composite came
# from a never-written row: a dark dot grid on goalie pads, blockers, sticks
# (documentation/renderer.md section 3.1).
#
# Plays two CPU-vs-CPU Play Now loads with scripts\e2e\bench_playnow.ps1 -Classic,
# the first at 720p (control), the second at 1080p, both with
# NHL_VK_READBACK_DUMP_DIR set (the SDK writes each composite's readback there),
# then runs composite_readback_compare.py on the dump folders: in each composite,
# no class of pixel (X/Y even/odd) may stand out from its neighbours.
#
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\composite_1080p_test.ps1 -GameRoot <game dir>
#   -Exe <path>    build to test (default the dev build); its folder gets the light
#                  test nhl_enhancements.ini, so give a test copy
#   -Label <name>  run name (default "after"); output in out\e2e\composite-1080p
#   -Ref <dir>     an earlier 720p dump folder to include (skips the first match)
#   -No720         skip the 720p control match
#   -Seconds <n>   seconds of play after the load (default 5; composites build at load)
# Result: out\e2e\composite-1080p\summary_<label>.txt, last line "result: PASS",
# and <label>_NN.png (largest 1080p composites). Exit code 0 on PASS.
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [string]$Label = "after",
    [string]$Ref = "",
    [int]$Seconds = 5,
    [switch]$No720
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$exePath = if ([IO.Path]::IsPathRooted($Exe)) { $Exe } else { Join-Path $repo $Exe }
$out = Join-Path $repo "out\e2e\composite-1080p"
New-Item -ItemType Directory -Force $out | Out-Null

# Light test settings (small window, no extras); the resolution comes from NHL_VK_SS.
Set-Content -Path (Join-Path (Split-Path $exePath) "nhl_enhancements.ini") -Value (@(
    "display_mode=0", "fullscreen=0", "window_width=640", "window_height=360", "render_1080p=0",
    "supersampling=1", "anisotropic=0", "fxaa=0", "shadow_filter_linear=0", "ffx_effect=bilinear",
    "fps_cap=60") -join "`n")

function Invoke-Load([string]$tag, [string]$ss) {
    $dump = Join-Path $out "$tag-dump"
    if (Test-Path $dump) { Remove-Item -Recurse -Force $dump }
    New-Item -ItemType Directory -Force $dump | Out-Null
    & powershell -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot "bench_playnow.ps1") `
        -GameRoot $GameRoot -Exe $exePath -Classic -Seconds $Seconds -FpsCap 60 -Tag "composite-$tag" `
        -Env "NHL_VK_SS=$ss,NHL_VK_WINDOW=640x360,NHL_VK_FULLSCREEN=0,NHL_VK_READBACK_DUMP_DIR=$dump" | Out-Host
    $n = @(Get-ChildItem $dump -Filter "rb*.bin").Count
    Write-Host "[composite] $tag ($ss x): $n composite readbacks dumped"
    if ($n -eq 0) { throw "no composite dumps in $dump (SDK without NHL_VK_READBACK_DUMP_DIR, or the match never loaded)" }
    return $dump
}

$refDump = if ($Ref) { $Ref } elseif ($No720) { $null } else { Invoke-Load "$Label-720p" "1" }
$testDump = Invoke-Load "$Label-1080p" "1.5"
$dumps = @(@($refDump, $testDump) | Where-Object { $_ })
& py (Join-Path $PSScriptRoot "composite_readback_compare.py") $out $Label @dumps
exit $LASTEXITCODE
