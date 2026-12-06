# Measures the frames that actually reach the screen against the game's own swap
# counter, for one launch configuration.
#
#   powershell -File scripts\e2e\present_probe.ps1 -GameRoot <game dir> -Tag cap144 -FpsCap 144
#   -Env "NHL_VK_FULLSCREEN=1"     extra environment for the launch (k=v,k=v)
#   -ExtraArgs "--flag=value"      extra game command-line flags (space separated)
#   -PresentMon <exe>              PresentMon CLI (default %USERPROFILE%\tools\presentmon)
#
# Boots the build through scripts\e2e\bench_playnow.ps1 (saved-profile quick path),
# waits until play has started, records with PresentMon and samples GPU load,
# then closes the game and prints tools\analysis\present_probe_summary.py's line: the
# in-game counter ([nhl-present], frames presented to the window), PresentMon's
# view, the game's swap rate ([nhl-vk-fps]) and GPU load.
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [Parameter(Mandatory = $true)][string]$Tag,
    [int]$FpsCap = -1,
    [string]$Env = "",
    [string]$PresentMon = "$env:USERPROFILE\tools\presentmon\PresentMon-2.6.0-x64.exe",
    [int]$Seconds = 15,
    [string]$ExtraArgs = ""
)
if (-not $env:NHL_MUTE) { $env:NHL_MUTE = "1" }   # test copies stay silent (NHL_MUTE=0 to hear them)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$run = Join-Path $repo "out\bench\$Tag"
$log = Join-Path $run "bench.log"
# The build bench_playnow.ps1 runs by default (no -Exe is passed): only its copies are touched.
$exePath = Join-Path $repo "out\build\win-amd64-vk-opt\nhllegacy.exe"

# bench_playnow.ps1 in its own process. Empty arguments are dropped by Windows
# PowerShell when starting a process, so only pass -Env when it is set.
$benchArgs = @("-ExecutionPolicy", "Bypass", "-File", "`"$(Join-Path $repo 'scripts\e2e\bench_playnow.ps1')`"",
               "-GameRoot", "`"$GameRoot`"", "-Tag", $Tag, "-FpsCap", "$FpsCap", "-Seconds", "120",
               "-Cache", "`"$(Join-Path $repo 'out\bench\cache')`"")
if ($Env) { $benchArgs += @("-Env", "`"$Env`"") }
if ($ExtraArgs) { $benchArgs += @("-ExtraArgs", "`"$ExtraArgs`"") }
$bench = Start-Process -FilePath "powershell" -ArgumentList $benchArgs -PassThru -WindowStyle Hidden
Write-Host "[probe] $Tag launching (cap $FpsCap$(if ($Env) { ", $Env" }))"

$deadline = (Get-Date).AddSeconds(420)
while ((Get-Date) -lt $deadline) {
    Start-Sleep -Seconds 2
    if ((Test-Path $log) -and (Select-String -Path $log -Pattern "\[dev-pad\] mark ingame" -Quiet)) { break }
}
Start-Sleep -Seconds 10
# Unfocused windows get throttled, so put the game in front before measuring.
# Windows only lets a background process take the foreground right after a key
# event, hence the Alt tap.
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class Fg {
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
}
'@
$game = Get-Process nhllegacy -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exePath } | Select-Object -First 1
if ($game -and $game.MainWindowHandle -ne [IntPtr]::Zero) {
    [Fg]::keybd_event(0x12, 0, 0, [UIntPtr]::Zero)   # Alt down
    [Fg]::keybd_event(0x12, 0, 2, [UIntPtr]::Zero)   # Alt up
    [Fg]::ShowWindow($game.MainWindowHandle, 9) | Out-Null   # SW_RESTORE
    [Fg]::SetForegroundWindow($game.MainWindowHandle) | Out-Null
}
Start-Sleep -Seconds 2
$csv = Join-Path $run "presentmon.csv"
$gpu = @()
$pm = Start-Process -FilePath $PresentMon -PassThru -WindowStyle Hidden -ArgumentList @(
    "--process_name", "nhllegacy.exe", "--output_file", "`"$csv`"", "--timed", "$Seconds",
    "--terminate_after_timed", "--stop_existing_session", "--no_console_stats")
for ($i = 0; $i -lt $Seconds; $i++) {
    $line = (& nvidia-smi -q -d UTILIZATION | Select-String -Pattern "^\s+GPU\s+:" | Select-Object -First 1)
    if ($line) { $gpu += [int](($line.Line -split ":")[1].Trim().TrimEnd(" %")) }
    Start-Sleep -Seconds 1
}
$pm.WaitForExit(30000) | Out-Null
Get-Process nhllegacy -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exePath } | Stop-Process -Force
if (-not $bench.HasExited) { $bench.Kill() }

$gpuAvg = if ($gpu.Count) { ($gpu | Measure-Object -Average).Average } else { -1 }
python (Join-Path $repo "tools\analysis\present_probe_summary.py") $csv $log $Tag $gpuAvg
