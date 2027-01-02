# The Aspect ratio setting in one computer-against-computer match on the direct renderer: goes through every
# choice while the match runs, then with the score bar at the screen's edges, then over the pause menu and back to the main picture. The artifact is
# out\bench\<Tag>\sheet.png: every shot at the shape the player sees, for checking by eye that the players and
# the HUD's round logo are not stretched and the rink goes on to the edges. It fails by itself when a choice is
# not what the renderer then measures and shows, when the match never starts, or on a crash. It also fails if a menu
# before or after the match is shown at another shape than 16:9 (the match is left through the pause menu), or if the
# match's cutscenes go back to 16:9 by themselves.
#
# Usage (repo root; needs tools/e2e/bench_playnow.ps1's profile template):
#   powershell -ExecutionPolicy Bypass -File tools\e2e\aspect_shots.ps1 -GameRoot <game>
#   -Ratios <a,b>   only these (keys of shared/renderer/core/aspect.h)
#   -Window <WxH>   the game's window; "auto" has to come out as its shape (default 1200x500)
#   -Scale <n>      internal resolution, NHL_VK_SS (default 1)
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [string]$Tag = "aspect",
    [string[]]$Ratios = @("16:9", "16:10", "21:9", "2.4:1", "32:9", "9:16", "9:21", "auto"),
    [string]$Window = "1200x500",
    [string]$Scale = "1",
    [string]$Env = ""
)
if (-not $env:NHL_MUTE) { $env:NHL_MUTE = "1" }
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$run = Join-Path $repo "out\bench\$Tag"
$Ratios = @($Ratios | ForEach-Object { $_ -split "," })
$w, $h = $Window -split "x"
$expect = @{ "16:9" = 16 / 9; "16:10" = 1.6; "21:9" = 64 / 27; "2.4:1" = 2.4; "32:9" = 32 / 9; "9:16" = 9 / 16; "9:21" = 27 / 64; "auto" = [double]$w / [double]$h }
function Name([string]$key) { $key -replace "[:.]", "-" }

$moves = @()
foreach ($r in $Ratios) { $moves += @("aspect $r", "wait 1500", "mark play $r", "shot play_$(Name $r)") }
$moves += @("hudedges on")
foreach ($r in $Ratios) { $moves += @("aspect $r", "wait 1000", "mark edges $r", "shot edges_$(Name $r)") }
$moves += @("hudedges off", "aspect 16:9", "START", "wait 2500")
foreach ($r in $Ratios) { $moves += @("aspect $r", "wait 1000", "mark pause $r", "shot pause_$(Name $r)") }
# Exit (last item, its question answered with Yes): back in the menus, which are 16:9 whatever is chosen.
$moves += @("aspect 2.4:1", "UP", "wait 800", "shot exit_1", "A", "wait 2000", "UP", "wait 500", "shot exit_2", "A", "wait 15000", "mark menu after", "shot menu_after")
$pad = Join-Path $env:TEMP "nhl_aspect_$Tag.txt"
Set-Content $pad $moves -Encoding ascii
$envs = @("NHL_DIRECT_RENDERER=1", "NHL_VK_FULLSCREEN=0", "NHL_VK_WINDOW=$Window", "NHL_VK_SS=$Scale", "NHL_ASPECT=2.4:1")
if ($Env) { $envs += $Env }
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot "bench_playnow.ps1") -GameRoot $GameRoot -Exe $Exe `
    -FpsCap 60 -Seconds 70 -Tag $Tag -PadMoves $pad -Env ($envs -join ",") | Where-Object { $_ -match "^\[bench\]|^fps" }
if ($LASTEXITCODE) { throw "the match did not run (see $run)" }

# What was on screen at each mark.
$shown = 0.0; $fails = 0; $seen = @{}; $wide = $false; $intro = $true; $back = 0
foreach ($line in Get-Content (Join-Path $run "bench.log")) {
    if ($line -match "\[aspect\] shown at ([\d.]+)") {
        $shown = [double]$Matches[1]
        # Until play is measured the choice is 2.4:1: once the match shows it, it has to stay.
        if ($intro) { if ($shown -gt 2.3) { $wide = $true } elseif ($wide) { $back++ } }
    }
    if ($line -match "\[dev-pad\] mark ingame") { $intro = $false }
    if ($line -match "\[dev-pad\] mark menu after") {
        $good = [math]::Abs($shown / (16 / 9) - 1) -lt 0.01; if (-not $good) { $fails++ }
        Write-Host ("{0}  menu after the match shown at {1:N3}" -f $(if ($good) { "PASS" } else { "FAIL" }), $shown); $after = $true
    }
    if ($line -match "\[dev-pad\] mark (play|edges|pause) (\S+)") {
        $want = $expect[$Matches[2]]; $good = [math]::Abs($shown / $want - 1) -lt 0.01
        if (-not $good) { $fails++ }
        $seen["$($Matches[1])_$(Name $Matches[2])"] = $shown
        Write-Host ("{0}  {1,-5} {2,-6} shown at {3:N3}, wanted {4:N3}" -f $(if ($good) { "PASS" } else { "FAIL" }), $Matches[1], $Matches[2], $shown, $want)
    }
}
if (-not $after) { $fails++; Write-Host "FAIL  the menus after the match were not reached" }
Write-Host "$(if ($back) { $fails++; 'FAIL' } else { 'PASS' })  went back to 16:9 by itself in the intro: $back times"
if ($seen.Count -ne 3 * $Ratios.Count) { $fails++; Write-Host "FAIL  only $($seen.Count) of $(3 * $Ratios.Count) checks were reached" }

Add-Type -AssemblyName System.Drawing
$cell = 420; $row = 450
$sheet = New-Object Drawing.Bitmap ($cell * 4), ($row * [int][math]::Ceiling(3 * $Ratios.Count / 4))
$g = [Drawing.Graphics]::FromImage($sheet); $g.InterpolationMode = "HighQualityBicubic"; $g.Clear([Drawing.Color]::FromArgb(40, 44, 60))
$font = New-Object Drawing.Font "Segoe UI", 12; $i = 0
foreach ($kind in "play", "edges", "pause") {
    foreach ($r in $Ratios) {
        $key = "${kind}_$(Name $r)"; $file = Join-Path $run "$key.png"
        $x = $cell * ($i % 4); $y = $row * [int][math]::Floor($i / 4); ++$i
        $g.DrawString("$kind $r", $font, [Drawing.Brushes]::White, $x + 6, $y + 2)
        if (-not (Test-Path $file) -or -not $seen[$key]) { continue }
        $a = $seen[$key]; $pw = [math]::Min($cell - 12, ($row - 36) * $a); $ph = $pw / $a
        $image = [Drawing.Image]::FromFile($file)
        $g.DrawImage($image, [Drawing.RectangleF]::new($x + 6, $y + 28, $pw, $ph)); $image.Dispose()
    }
}
$sheet.Save((Join-Path $run "sheet.png")); $g.Dispose(); $sheet.Dispose()
Write-Host "artifact: $(Join-Path $run 'sheet.png')"
if ($fails) { Write-Host "FAIL  $fails"; exit 1 }
Write-Host "PASS"
