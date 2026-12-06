# Before/after test of the 3 on 3 outdoor rink's ice (documentation/online/eashl-3v3.md): two 3 on 3 Play Now
# matches from scripts/e2e/rink_shots.ps1, the first with the fix off (NHL_3V3_OUTDOOR_ICE=0: the
# white rectangles), the second with it on, and one image with each pair of shots side by side:
# out\bench\winter-rink-test\before_after.png (left before, right after). -Open shows it.
#
# Usage (repo root):
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\winter_rink_test.ps1 -GameRoot <game> -Open
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [int]$Shots = 3,
    [switch]$Open,
    [switch]$SkipRuns   # only rebuild the image from the last runs
)
if (-not $env:NHL_MUTE) { $env:NHL_MUTE = "1" }   # test copies stay silent (NHL_MUTE=0 to hear them)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$out = Join-Path $repo "out\bench\winter-rink-test"
New-Item -ItemType Directory -Force $out | Out-Null
$rink = Join-Path $PSScriptRoot "rink_shots.ps1"
if (-not $SkipRuns) {
foreach ($side in @(@("winter-rink-before", "NHL_3V3_OUTDOOR_ICE=0"), @("winter-rink-after", ""))) {
    Write-Host "[winter] $($side[0])"
    $rinkArgs = @("-ExecutionPolicy", "Bypass", "-File", $rink, "-GameRoot", $GameRoot, "-Exe", $Exe,
                  "-Tag", $side[0], "-ThreeOnThree", "-Shots", "$Shots")
    if ($side[1]) { $rinkArgs += @("-Env", $side[1]) }
    & powershell @rinkArgs
    if ($LASTEXITCODE) { throw "$($side[0]) failed" }
}
}
# The fix's own log line proves which run had it.
$before = Join-Path $repo "out\bench\winter-rink-before"
$after = Join-Path $repo "out\bench\winter-rink-after"
$laidBefore = @(Select-String -Path "$before\bench.log" -Pattern "laid onto the outdoor ice").Count
$laidAfter = @(Select-String -Path "$after\bench.log" -Pattern "laid onto the outdoor ice").Count
Write-Host "[winter] decals laid onto the ice: before $laidBefore, after $laidAfter (expected 0 and 3)"

Add-Type -AssemblyName System.Drawing
# The shots both runs took.
$names = @("04_gameplay") + @(Get-ChildItem $before -Filter "play_*.png" | Sort-Object Name | ForEach-Object BaseName) |
    Where-Object { (Test-Path "$before\$_.png") -and (Test-Path "$after\$_.png") }
$w = 800; $h = 450; $head = 40
$img = New-Object Drawing.Bitmap ($w * 2), ($head + $h * $names.Count)
$g = [Drawing.Graphics]::FromImage($img)
$g.Clear([Drawing.Color]::Black)
$big = New-Object Drawing.Font "Arial", 20, ([Drawing.FontStyle]::Bold)
$small = New-Object Drawing.Font "Arial", 13, ([Drawing.FontStyle]::Bold)
$g.DrawString("BEFORE (fix off)", $big, [Drawing.Brushes]::OrangeRed, 10, 6)
$g.DrawString("AFTER (fix on)", $big, [Drawing.Brushes]::LimeGreen, $w + 10, 6)
for ($i = 0; $i -lt $names.Count; $i++) {
    foreach ($col in 0, 1) {
        $file = Join-Path @($before, $after)[$col] "$($names[$i]).png"
        if (-not (Test-Path $file)) { continue }
        $im = [Drawing.Image]::FromFile($file)
        $g.DrawImage($im, $col * $w, $head + $i * $h, $w, $h); $im.Dispose()
        $g.FillRectangle([Drawing.Brushes]::Black, $col * $w, $head + $i * $h + $h - 24, 120, 24)
        $g.DrawString($names[$i], $small, [Drawing.Brushes]::Yellow, $col * $w + 4, $head + $i * $h + $h - 23)
    }
}
$g.DrawLine((New-Object Drawing.Pen ([Drawing.Color]::White), 3), $w, 0, $w, $img.Height)
$file = Join-Path $out "before_after.png"
$img.Save($file)
Write-Host "[winter] $file"
if ($laidBefore -ne 0 -or $laidAfter -ne 3) { Write-Host "[winter] FAIL: the fix was not on/off as expected"; exit 1 }
if ($Open) { Start-Process $file }
