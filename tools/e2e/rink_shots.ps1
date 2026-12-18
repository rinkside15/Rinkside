# Rink screenshots from one CPU-vs-CPU Play Now match, for checking how the ice draws, with a
# contact sheet of them as the artifact (out\bench\<Tag>\sheet.png).
#
# -ThreeOnThree plays it as EASHL 3 on 3 (NHL_3V3=1: the outdoor rink). -Diag steps the
# renderer's draw experiments while the match runs (NHL_VK_DIAG_FILE, shared/renderer/core/
# nhl_vk_backend.cpp), one per shot, so one match can bisect which draws paint something:
#   -Diag "log;dims=1024x2048;dims=32x32;blend;alphatest;addr=1A2B3000"
# (steps split on ';', tokens in a step on spaces or commas; each shot is play_NN.png; the log's [nhl-vk-diag] lines name the step and, with "log", the
# bound textures). Without -Diag it takes -Shots plain shots.
#
# Usage (repo root):
#   powershell -ExecutionPolicy Bypass -File tools\e2e\rink_shots.ps1 -GameRoot <game> -Tag winter -ThreeOnThree
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [string]$Tag = "rink",
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [switch]$ThreeOnThree,
    [string]$Diag = "",
    [int]$Shots = 4,
    [int]$StepMs = 5000,
    [string]$Env = ""
)
if (-not $env:NHL_MUTE) { $env:NHL_MUTE = "1" }   # test copies stay silent (NHL_MUTE=0 to hear them)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$run = Join-Path $repo "out\bench\$Tag"
$diagFile = Join-Path $env:TEMP "nhl_rink_diag_$Tag.txt"
Set-Content -Path $diagFile -Value "" -Encoding ascii
$steps = @($Diag -split ";" | Where-Object { $_ })
$n = if ($steps.Count) { $steps.Count } else { $Shots }
$secs = [int][math]::Ceiling($StepMs * ($n + 1) / 1000)
# A small window at the lowest resolution: the test copy stays light on the PC.
$envs = @("NHL_VK_FULLSCREEN=0", "NHL_VK_WINDOW=960x540", "NHL_VK_SS=1", "NHL_VK_SHADOW_FILTER=0",
          "NHL_VK_SHADOW_BLUR=0", "NHL_VK_DIAG_FILE=$diagFile")
if ($ThreeOnThree) { $envs += "NHL_3V3=1" }
if ($Env) { $envs += $Env }
$bench = Start-Process powershell -PassThru -WindowStyle Hidden -ArgumentList @(
    "-ExecutionPolicy", "Bypass", "-File", "`"$repo\tools\e2e\bench_playnow.ps1`"", "-GameRoot", "`"$GameRoot`"",
    "-Exe", "`"$Exe`"", "-Classic", "-FpsCap", "60", "-Tag", $Tag, "-Seconds", "$secs", "-Shots", "$n",
    "-Env", "`"$($envs -join ',')`"")
# bench_playnow takes 04_gameplay.png and then a shot every $secs / ($n + 1) s.
$step = [int]($secs * 1000 / ($n + 1))
while (-not (Test-Path (Join-Path $run "04_gameplay.png"))) {
    if ($bench.HasExited) { throw "the match never reached gameplay (see $run)" }
    Start-Sleep -Milliseconds 250
}
$t0 = Get-Date
for ($k = 1; $k -le $steps.Count; $k++) {
    $at = $t0.AddMilliseconds(($k - 0.6) * $step)
    while ((Get-Date) -lt $at) { Start-Sleep -Milliseconds 100 }
    Set-Content -Path $diagFile -Value $steps[$k - 1] -Encoding ascii
    Write-Host ("play_{0:D2}: {1}" -f $k, $steps[$k - 1])
}
$bench.WaitForExit()

Add-Type -AssemblyName System.Drawing
$files = @(Get-ChildItem $run -Filter "04_gameplay.png") + @(Get-ChildItem $run -Filter "play_*.png" | Sort-Object Name)
$w = 640; $h = 360; $cols = 2; $rows = [math]::Ceiling($files.Count / $cols)
$sheet = New-Object Drawing.Bitmap ($w * $cols), ($h * $rows)
$g = [Drawing.Graphics]::FromImage($sheet)
$font = New-Object Drawing.Font "Arial", 14, ([Drawing.FontStyle]::Bold)
for ($i = 0; $i -lt $files.Count; $i++) {
    $im = [Drawing.Image]::FromFile($files[$i].FullName)
    $x = ($i % $cols) * $w; $y = [math]::Floor($i / $cols) * $h
    $g.DrawImage($im, $x, $y, $w, $h); $im.Dispose()
    $label = $files[$i].BaseName
    if ($label -match "^play_(\d+)$" -and $steps.Count) { $label += " " + $steps[[int]$Matches[1] - 1] }
    $g.FillRectangle([Drawing.Brushes]::Black, $x, $y + $h - 26, 8 + 10 * $label.Length, 26)
    $g.DrawString($label, $font, [Drawing.Brushes]::Yellow, $x + 4, $y + $h - 25)
}
$out = Join-Path $run "sheet.png"
$sheet.Save($out)
Write-Host "[rink] $($files.Count) shots: $out"
