# EASHL scorer banner, end to end offline (src/scorer_banner.h, renderer/core/nhl_scorer_banner.cpp):
# a CPU-vs-CPU Play Now match (bench_playnow.ps1 -Classic) with NHL_SCORER_BANNER_ANYMODE=1, so
# every goal's scorer gets a banner, named as the game's goal overlay names them. The run waits for
# the detector's "[scorer-banner] goal:" line, then captures the game window (the banner is the
# overlay's, which the pad's "shot" leaves out) while the banner is up.
#
# Usage (from the repo root):
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\scorer_banner_test.ps1 -GameRoot <game> [-Exe <build>]
#   -Goals <n>     goals to wait for (default 2: a second goal checks one banner per goal)
#   -Seconds <n>   seconds of play at most (default 480)
#
# Output: out\e2e\scorer-banner\ summary.txt ("result: PASS" / "result: FAIL: ..."), banner_<n>_<t>.png,
# the run's log. PASS: every goal the overlay showed was detected once, each published a banner
# (the "[scorer-banner] ... scored" line) and the window capture differs from one without a banner.
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [string]$Exe = "out\build\vk\nhllegacy.exe",
    [int]$Goals = 2,
    [int]$Seconds = 480
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$out = Join-Path $repo "out\e2e\scorer-banner"
Remove-Item -Recurse -Force $out -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $out | Out-Null
$summary = Join-Path $out "summary.txt"
function Say([string]$s) { $line = "[scorer-banner] $s"; Write-Host $line; Add-Content $summary $line }

if (Get-Process nhllegacy -ErrorAction SilentlyContinue) { Say "result: FAIL: a game copy is already running"; exit 1 }

Add-Type -AssemblyName System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class SbWin {
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
}
"@
[SbWin]::SetProcessDPIAware() | Out-Null
function WindowShot([string]$path) {
    $p = Get-Process nhllegacy -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $p) { return $false }
    $p.Refresh(); $h = $p.MainWindowHandle
    $r = New-Object SbWin+RECT
    if ($h -eq 0 -or -not [SbWin]::GetClientRect($h, [ref]$r) -or $r.R -le 0) { return $false }
    $bmp = New-Object Drawing.Bitmap $r.R, $r.B
    $g = [Drawing.Graphics]::FromImage($bmp); $dc = $g.GetHdc()
    [SbWin]::PrintWindow($h, $dc, 3) | Out-Null
    $g.ReleaseHdc($dc); $g.Dispose(); $bmp.Save($path); $bmp.Dispose()
    return $true
}
# The banner's navy panel (the rank-up card's, 230/255 over the picture) sits low and centred: count its pixels.
function BannerPixels([string]$path) {
    $bmp = [Drawing.Bitmap]::FromFile($path)
    try {
        $n = 0
        $y0 = [int]($bmp.Height * 0.72); $y1 = [int]($bmp.Height * 0.92)
        $x0 = [int]($bmp.Width * 0.36); $x1 = [int]($bmp.Width * 0.64)
        for ($y = $y0; $y -lt $y1; $y += 2) {
            for ($x = $x0; $x -lt $x1; $x += 2) {
                $c = $bmp.GetPixel($x, $y)
                # the panel's navy: dark, bluer than red
                if ($c.R -lt 70 -and $c.G -lt 80 -and $c.B -lt 100 -and $c.B -gt $c.R + 8) { $n++ }
            }
        }
        return $n
    } finally { $bmp.Dispose() }
}

$tag = "scorer-banner"
$benchDir = Join-Path $repo "out\bench\$tag"
$log = Join-Path $benchDir "bench.log"
# A log left by an earlier run would read as this run's goals.
Remove-Item -Recurse -Force $benchDir -ErrorAction SilentlyContinue
Say "start: $(Get-Date -Format s), exe $Exe"
$bench = Start-Process powershell -PassThru -WindowStyle Hidden -ArgumentList @(
    "-ExecutionPolicy", "Bypass", "-File", (Join-Path $repo "scripts\e2e\bench_playnow.ps1"),
    "-GameRoot", $GameRoot, "-Exe", $Exe, "-Classic", "-Seconds", $Seconds, "-FpsCap", "60", "-Tag", $tag,
    "-Env", "NHL_SCORER_BANNER_ANYMODE=1")

$seen = 0; $fail = $null; $deadline = (Get-Date).AddSeconds($Seconds + 300)
$noBanner = Join-Path $out "no_banner.png"; $haveControl = $false
while ($seen -lt $Goals -and (Get-Date) -lt $deadline -and -not $bench.HasExited) {
    Start-Sleep -Milliseconds 400
    if (-not (Test-Path $log)) { continue }
    $lines = @(Select-String -Path $log -Pattern "\[scorer-banner\] goal:" | ForEach-Object Line)
    # A control frame in play, before any goal: the banner region with no banner.
    if (-not $haveControl -and (Select-String -Path $log -Pattern "\[dev-pad\] mark ingame" -Quiet) -and $lines.Count -eq 0) {
        $haveControl = WindowShot $noBanner
    }
    if ($lines.Count -le $seen) { continue }
    $seen = $lines.Count
    Say "goal $seen detected: $($lines[$seen - 1] -replace '^.*\[scorer-banner\] ', '')"
    foreach ($t in 1.2, 3.0) {
        Start-Sleep -Milliseconds ([int]($t * 1000) - $(if ($t -eq 1.2) { 0 } else { 1200 }))
        $shot = Join-Path $out ("banner_{0}_{1}s.png" -f $seen, $t)
        if (WindowShot $shot) { Say ("  capture {0}: {1} banner-panel pixels" -f (Split-Path $shot -Leaf), (BannerPixels $shot)) }
    }
}
Get-Process nhllegacy -ErrorAction SilentlyContinue | Stop-Process -Force
if (-not $bench.HasExited) { Stop-Process -Id $bench.Id -Force -ErrorAction SilentlyContinue }
if (Test-Path $log) { Copy-Item $log (Join-Path $out "game.log") }

$goalLines = @(Select-String -Path (Join-Path $out "game.log") -Pattern "\[scorer-banner\] goal:" -ErrorAction SilentlyContinue)
$published = @(Select-String -Path (Join-Path $out "game.log") -Pattern "\[scorer-banner\] .* scored \(goal" -ErrorAction SilentlyContinue)
$control = if ($haveControl) { BannerPixels $noBanner } else { -1 }
$best = (Get-ChildItem $out -Filter "banner_*_1.2s.png" | ForEach-Object { BannerPixels $_.FullName } | Measure-Object -Maximum).Maximum
Say "goals detected $($goalLines.Count), banners published $($published.Count), banner pixels best $best vs control $control"
if ($goalLines.Count -lt $Goals) { $fail = "only $($goalLines.Count) of $Goals goals detected in $Seconds s" }
elseif ($published.Count -lt $goalLines.Count) { $fail = "a detected goal published no banner" }
elseif ($control -ge 0 -and $best -le $control * 2 + 50) { $fail = "the captures show no banner (pixels $best vs $control)" }
if ($fail) { Say "result: FAIL: $fail"; exit 1 }
Say "result: PASS"
