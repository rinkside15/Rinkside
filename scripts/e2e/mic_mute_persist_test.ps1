# E2E: F7 (microphone mute) is kept across a restart (voice_mic_muted, online/client/social/voice.cpp).
#
#   powershell -File scripts\e2e\mic_mute_persist_test.ps1 -GameRoot <game dir> -Dir <run dir>
#     -Exe <path>   build to test (default: the dev build; its ini, next to the exe, is
#                   backed up and restored)
#
# Run 1 starts with voice_mic_muted absent, waits for the game window, presses F7 (a
# real key press into the focused window) and checks the log says "microphone muted"
# and the ini holds voice_mic_muted=1. Run 2 starts again and checks the log says
# "microphone starts muted", then presses F7 and checks voice_mic_muted=0.
# Writes <Dir>\result.txt (PASS/FAIL per step) beside both logs.
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [Parameter(Mandatory = $true)][string]$Dir,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [int]$BootSec = 60
)
if (-not $env:NHL_MUTE) { $env:NHL_MUTE = "1" }   # test copies stay silent (NHL_MUTE=0 to hear them)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$exePath = if ([IO.Path]::IsPathRooted($Exe)) { $Exe } else { Join-Path $repo $Exe }
$ini = Join-Path (Split-Path -Parent $exePath) "nhl_enhancements.ini"
$backup = Join-Path $Dir "ini.backup"
New-Item -ItemType Directory -Force $Dir, (Join-Path $Dir "cache"), (Join-Path $Dir "user") | Out-Null
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class MuteKeys {
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
}
"@
function IniValue { (Get-Content $ini -ErrorAction SilentlyContinue | Where-Object { $_ -like "voice_mic_muted=*" }) -replace "^voice_mic_muted=", "" }
function ReadLog([string]$log) {
    if (-not (Test-Path $log)) { return "" }
    $f = [IO.File]::Open($log, 'Open', 'Read', 'ReadWrite')
    try { return (New-Object IO.StreamReader($f)).ReadToEnd() } finally { $f.Close() }
}
function Run([string]$tag, [scriptblock]$check) {
    $log = Join-Path $Dir "$tag.log"; Remove-Item $log -ErrorAction SilentlyContinue
    $env:NHL_VK_BACKEND = "1"; Remove-Item Env:NHL_VOICE_MIC_MUTED -ErrorAction SilentlyContinue
    $p = Start-Process -FilePath $exePath -WorkingDirectory $Dir -PassThru -ArgumentList @(
        "--game_data_root", "`"$GameRoot`"", "--user_data_root", "`"$Dir\user`"",
        "--cache_root", "`"$Dir\cache`"", "--log_file", "`"$log`"")
    try {
        $deadline = (Get-Date).AddSeconds($BootSec)
        while (-not $p.HasExited -and $p.MainWindowHandle -eq 0 -and (Get-Date) -lt $deadline) { Start-Sleep 1; $p.Refresh() }
        Start-Sleep 15  # past the boot movies, the overlay is up
        & $check $p $log
    } finally {
        if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit(10000) | Out-Null }
    }
}
function PressF7($p) {
    # An Alt tap first, or Windows refuses to hand focus to another process's window.
    [MuteKeys]::keybd_event(0x12, 0, 0, [UIntPtr]::Zero); [MuteKeys]::keybd_event(0x12, 0, 2, [UIntPtr]::Zero)
    [MuteKeys]::ShowWindow($p.MainWindowHandle, 9) | Out-Null
    [MuteKeys]::SetForegroundWindow($p.MainWindowHandle) | Out-Null; Start-Sleep -Milliseconds 800
    [MuteKeys]::keybd_event(0x76, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 120
    [MuteKeys]::keybd_event(0x76, 0, 2, [UIntPtr]::Zero); Start-Sleep 2
}
$results = @()
function Step([string]$name, [bool]$ok) { $script:results += "$(if ($ok) {'PASS'} else {'FAIL'})  $name"; Write-Host $script:results[-1] }

if (Test-Path $ini) { Copy-Item $ini $backup -Force }
try {
    if (Test-Path $ini) { (Get-Content $ini) | Where-Object { $_ -notlike "voice_mic_muted=*" } | Set-Content $ini -Encoding ascii }
    Run "run1" {
        param($p, $log)
        Step "run 1 starts unmuted (no 'starts muted' line)" (-not (ReadLog $log).Contains("microphone starts muted"))
        PressF7 $p
        Step "run 1 F7 logs 'microphone muted'" ((ReadLog $log).Contains("[voice] microphone muted"))
        Step "run 1 ini voice_mic_muted=1" ((IniValue) -eq "1")
    }
    Run "run2" {
        param($p, $log)
        Step "run 2 (restart) logs 'microphone starts muted'" ((ReadLog $log).Contains("[voice] microphone starts muted"))
        PressF7 $p
        Step "run 2 F7 logs 'microphone on'" ((ReadLog $log).Contains("[voice] microphone on"))
        Step "run 2 ini voice_mic_muted=0" ((IniValue) -eq "0")
    }
} finally {
    if (Test-Path $backup) { Copy-Item $backup $ini -Force }
}
$results | Set-Content (Join-Path $Dir "result.txt")
if ($results -match "^FAIL") { Write-Host "[mic-mute] FAILED ($Dir\result.txt)"; exit 1 }
Write-Host "[mic-mute] PASSED ($Dir\result.txt)"
