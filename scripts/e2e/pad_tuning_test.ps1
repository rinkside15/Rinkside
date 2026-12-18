# E2E: advanced controller settings (shared/input/pad_tuning.h) change the pad only when set.
#
#   powershell -File scripts\e2e\pad_tuning_test.ps1 -GameRoot <game dir> -Dir <run dir>
#     -Exe <path>   build to test (default: the dev build; its ini, next to the exe, is
#                   backed up and restored)
#
# Both runs drive pad 0 with the scripted pad (NHL_DEV_PAD) and NHL_PAD_TUNING_LOG=1:
#   defaults  no pad_* keys: no "[pad]" line at all (the pad is passed through untouched)
#   tuned     right stick 1.5x / 10 % anti / 90 % outer / snappy, LB<->LT, rumble 50 %,
#             extra pads ignored: the start-up summary line, a right stick at 16000 comes
#             out at the RinkStick curve's value (computed here, +-2), LB comes out as a
#             full LT and LT as LB, the left stick is passed through
# Writes <Dir>\result.txt (PASS/FAIL per check) beside both logs.
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [Parameter(Mandatory = $true)][string]$Dir,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [int]$BootSec = 25
)
if (-not $env:NHL_MUTE) { $env:NHL_MUTE = "1" }   # test copies stay silent (NHL_MUTE=0 to hear them)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$exePath = if ([IO.Path]::IsPathRooted($Exe)) { $Exe } else { Join-Path $repo $Exe }
$ini = Join-Path (Split-Path -Parent $exePath) "nhl_enhancements.ini"
$backup = Join-Path $Dir "ini.backup"
New-Item -ItemType Directory -Force $Dir, (Join-Path $Dir "cache"), (Join-Path $Dir "user") | Out-Null
$keys = "pad_ls_sens", "pad_ls_antidz", "pad_ls_outer", "pad_ls_curve", "pad_rs_sens", "pad_rs_antidz",
    "pad_rs_outer", "pad_rs_curve", "pad_remap", "pad_rumble", "pad_mute_p2"
function SetIni([hashtable]$values) {
    $lines = @(Get-Content $ini -ErrorAction SilentlyContinue | Where-Object { $keys -notcontains ($_ -split "=", 2)[0] })
    foreach ($k in $values.Keys) { $lines += "$k=$($values[$k])" }
    $lines | Set-Content $ini -Encoding ascii
}
function ReadLog([string]$log) {
    if (-not (Test-Path $log)) { return "" }
    $f = [IO.File]::Open($log, 'Open', 'Read', 'ReadWrite')
    try { return (New-Object IO.StreamReader($f)).ReadToEnd() } finally { $f.Close() }
}
function Run([string]$tag) {
    $log = Join-Path $Dir "$tag.log"; Remove-Item $log -ErrorAction SilentlyContinue
    $pad = Join-Path $Dir "$tag.pad.txt"; Set-Content $pad ""
    $env:NHL_VK_BACKEND = "1"; $env:NHL_DEV_PAD = $pad; $env:NHL_PAD_TUNING_LOG = "1"
    $p = Start-Process -FilePath $exePath -WorkingDirectory $Dir -PassThru -ArgumentList @(
        "--game_data_root", "`"$GameRoot`"", "--user_data_root", "`"$Dir\user`"",
        "--cache_root", "`"$Dir\cache`"", "--log_file", "`"$log`"")
    try {
        Start-Sleep $BootSec
        Add-Content $pad (@("RX 16000 1500", "wait 300", "LX 12000 1000", "wait 300", "LB 600", "wait 300", "LT 600", "wait 300", "mark done") -join "`r`n")
        $deadline = (Get-Date).AddSeconds(30)
        while (-not $p.HasExited -and (Get-Date) -lt $deadline -and -not (ReadLog $log).Contains("[dev-pad] mark done")) { Start-Sleep 1 }
        Start-Sleep 1
    } finally {
        if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit(10000) | Out-Null }
    }
    return ReadLog $log
}
$results = @()
function Step([string]$name, [bool]$ok) { $script:results += "$(if ($ok) {'PASS'} else {'FAIL'})  $name"; Write-Host $script:results[-1] }

# The RinkStick curve for the tuned right stick, at 16000 on X.
$r = 16000 / 32767.0
$rel = [math]::Min(1.0, [math]::Max(0.0, ($r - 0.05) / (0.90 - 0.05)))
$out = [math]::Pow([math]::Min(1.0, (0.10 + 0.90 * $rel) * 1.5), 0.65)
$expected = [math]::Round($out * 32767)

if (Test-Path $ini) { Copy-Item $ini $backup -Force }
try {
    SetIni @{}
    $log = Run "defaults"
    Step "defaults: the scripted pad ran" ($log.Contains("[dev-pad] mark done"))
    Step "defaults: no [pad] line (input untouched)" (-not $log.Contains("[pad]"))

    SetIni @{ pad_rs_sens = 150; pad_rs_antidz = 10; pad_rs_outer = 90; pad_rs_curve = 1; pad_rumble = 50; pad_mute_p2 = 1
              pad_remap = "A,B,X,Y,LT,RB,LB,RT,L3,R3,BACK,START,DPAD_UP,DPAD_DOWN,DPAD_LEFT,DPAD_RIGHT" }
    $log = Run "tuned"
    Step "tuned: the scripted pad ran" ($log.Contains("[dev-pad] mark done"))
    Step "tuned: start-up summary (right 1.50x/10%/90%/curve 1, LB->LT LT->LB, rumble 50%, extra pads ignored)" (
        $log -match "\[pad\] advanced controller settings: left 1\.00x/0%/100%/curve 0, right 1\.50x/10%/90%/curve 1, remap \[LB->LT LT->LB\], rumble 50%, extra pads ignored")
    $rs = [regex]::Match($log, "rs=\(16000,0\) -> buttons=\w+ lt=\d+ rt=\d+ ls=\(-?\d+,-?\d+\) rs=\((-?\d+),(-?\d+)\)")
    Step "tuned: right stick 16000 -> $expected (+-2): got $($rs.Groups[1].Value)" ($rs.Success -and [math]::Abs([int]$rs.Groups[1].Value - $expected) -le 2 -and $rs.Groups[2].Value -eq "0")
    Step "tuned: left stick 12000 passed through" ($log -match "ls=\(12000,0\) rs=\(0,0\) -> buttons=0000 lt=0 rt=0 ls=\(12000,0\)")
    Step "tuned: LB -> full LT, no LB" ($log -match "raw buttons=0100 lt=0 rt=0 \S+ \S+ -> buttons=0000 lt=255 rt=0")
    Step "tuned: LT -> LB, no LT" ($log -match "raw buttons=0000 lt=255 rt=0 \S+ \S+ -> buttons=0100 lt=0 rt=0")
} finally {
    if (Test-Path $backup) { Copy-Item $backup $ini -Force } else { SetIni @{} }
}
$results | Set-Content (Join-Path $Dir "result.txt")
if ($results -match "^FAIL") { Write-Host "[pad-tuning] FAILED ($Dir\result.txt)"; exit 1 }
Write-Host "[pad-tuning] PASSED ($Dir\result.txt)"
