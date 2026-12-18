# E2E: the game keeps the PC and screen awake while it runs (shared/app/nhllegacy_app.h, OnPostSetup).
# Report: a laptop played on a controller alone went to sleep mid-game (a pad never resets Windows'
# idle timer). Reads Windows' system execution state (CallNtPowerInformation SystemExecutionState,
# no admin needed) before the game starts, while it runs and after it closes: ES_SYSTEM_REQUIRED
# and ES_DISPLAY_REQUIRED must be on while it runs and the game must log "[power] keeping".
# Another app holding them (a video playing) makes "before" already on: the check then says so.
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\stay_awake_check.ps1 -GameRoot <game> -Dir <run dir>
#     -Exe <path>   build to test (default: the dev build)
# Writes <Dir>\result.txt and game.log. Light copy (640x360, 1x), no input needed, ~1 min.
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [Parameter(Mandatory = $true)][string]$Dir,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [int]$BootSec = 40
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$exePath = if ([IO.Path]::IsPathRooted($Exe)) { $Exe } else { Join-Path $repo $Exe }
if (-not (Test-Path $exePath)) { throw "build not found: $exePath" }
New-Item -ItemType Directory -Force $Dir | Out-Null
$Dir = (Resolve-Path $Dir).Path
$cache = Join-Path $Dir "cache"; $user = Join-Path $Dir "user"; $log = Join-Path $Dir "game.log"
Remove-Item -Recurse -Force $cache, $user, $log -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $cache, $user | Out-Null
Add-Type @'
using System; using System.Runtime.InteropServices;
public class Pwr {
  [DllImport("powrprof.dll")] static extern uint CallNtPowerInformation(int level, IntPtr inBuf, uint inLen, out uint outBuf, uint outLen);
  // SystemExecutionState (16): the ES_* flags in force for the whole system right now.
  public static uint State() { uint s; CallNtPowerInformation(16, IntPtr.Zero, 0, out s, 4); return s; }
}
'@
$ES_SYSTEM = 0x1; $ES_DISPLAY = 0x2
function Flags([uint32]$s) { "0x{0:x} (system {1}, display {2})" -f $s, [bool]($s -band $ES_SYSTEM), [bool]($s -band $ES_DISPLAY) }
$results = @()
function Step([string]$name, [bool]$ok, [string]$detail = "") {
    $script:results += "$(if ($ok) {'PASS'} else {'FAIL'})  $name$(if ($detail) { ": $detail" })"
    Write-Host "[awake] $($script:results[-1])"
}

$before = [Pwr]::State()
$results += "INFO  before the game: $(Flags $before)"
$env:NHL_VK_BACKEND = "1"; $env:NHL_VK_WINDOW = "640x360"; $env:NHL_VK_SS = "1"
Remove-Item Env:NHL_DEV_PAD -ErrorAction SilentlyContinue
$p = Start-Process -FilePath $exePath -WorkingDirectory $Dir -PassThru -ArgumentList @(
    "--game_data_root", "`"$GameRoot`"", "--user_data_root", "`"$user`"",
    "--cache_root", "`"$cache`"", "--log_file", "`"$log`"")
try { $p.PriorityClass = 'BelowNormal' } catch {}
try {
    Start-Sleep $BootSec
    $during = [Pwr]::State()
    $both = ($during -band ($ES_SYSTEM -bor $ES_DISPLAY)) -eq ($ES_SYSTEM -bor $ES_DISPLAY)
    $note = if (($before -band 3) -eq 3) { " (another app already held both before the game: not conclusive)" } else { "" }
    Step "while the game runs, Windows keeps the PC and the display awake" $both "$(Flags $during)$note"
    $text = Get-Content $log -Raw
    Step "the game asked to keep them awake" ($text -match '\[power\] keeping the PC and display awake')
    Step "the game is still running" (-not $p.HasExited)
} finally {
    if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit(10000) | Out-Null }
    Remove-Item Env:NHL_VK_WINDOW, Env:NHL_VK_SS -ErrorAction SilentlyContinue
}
Start-Sleep 2
$results += "INFO  after the game closed: $(Flags ([Pwr]::State()))"
$results += "RESULT $(if ($results -match '^FAIL') { 'FAIL' } else { 'PASS' })"
$results | Set-Content (Join-Path $Dir "result.txt")
$results | Select-Object -Last 2 | ForEach-Object { Write-Host "[awake] $_" }
exit $(if ($results[-1] -eq 'RESULT PASS') { 0 } else { 1 })
