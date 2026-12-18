# Hometown Remix jerseys in the game (tools/content/hometown_remix.py): boots a copy with a fresh profile on
# a game root that has the jerseys, walks to Play Now's Select Jerseys with the scripted pad
# (NHL_DEV_PAD, shared/diagnostics/dev_pad.cpp) and shoots every jersey the home side lists (jersey_NN.png: the
# list must end with "Hometown Remix"). With -Pick N it then takes the jersey N steps (-Step, d-pad DOWN) away,
# starts the match and shoots the ice (ice_NN.png: the players wear the remix). Light settings
# (640x360 window, lowest quality: the ini next to -Exe is the user's own, so they come from env).
#
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\hometown_remix_check.ps1 -Exe <nhllegacy.exe> -GameRoot <game> [-Pick N] [-Presses 15]
#
# Shots and the log land in out\hometown\<tag>. Passes when the game reached Select Jerseys (and, with
# -Pick, live play) without exiting; the shots are the evidence to look at.
param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [int]$Pick = -1,
    [int]$Presses = 15,
    [string]$Step = "DOWN",   # one jersey on, home side (d-pad; the right stick does nothing here)
    [string]$Tag = ""
)
$ErrorActionPreference = "Stop"
if (-not $env:NHL_MUTE) { $env:NHL_MUTE = "1" }
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
if (-not $Tag) { $Tag = Get-Date -Format "yyyyMMdd-HHmmss" }
$run = Join-Path $repo "out\hometown\$Tag"
if (Test-Path $run) { Remove-Item -Recurse -Force $run }
New-Item -ItemType Directory -Force (Join-Path $run "user"), (Join-Path $run "cache") | Out-Null
Set-Content -Path (Join-Path $run "user\language.txt") -Value "0" -Encoding ascii   # no language picker
$pad = Join-Path $run "pad.txt"; $log = Join-Path $run "game.log"
Set-Content -Path $pad -Value ""
. (Join-Path $PSScriptRoot "logscan.ps1")
function Send([string[]]$lines) {
    for ($try = 1; ; $try++) {
        try { Add-Content -Path $pad -Value ($lines -join "`r`n"); return }
        catch [System.IO.IOException] { if ($try -ge 20) { throw }; Start-Sleep -Milliseconds 100 }
    }
}
function LastDraws { $m = LogMatch $log "draws/frame=(\d+)" -Last; if ($m) { [int]$m.Groups[1].Value } else { 0 } }
function Fail([string]$why) {
    Send @("shot 99_stuck"); Start-Sleep -Seconds 2
    if (-not $p.HasExited) { $p.Kill() }
    Write-Host "[hometown] FAILED: $why (see $run)"; exit 1
}

$env:NHL_VK_BACKEND = "1"; $env:NHL_DEV_PAD = $pad
$env:NHL_VK_WINDOW = "640x360"; $env:NHL_VK_SS = "1"; $env:NHL_TEST_LIGHT = "1"
$gameArgs = @("--game_data_root", "`"$GameRoot`"", "--user_data_root", "`"$(Join-Path $run 'user')`"",
              "--cache_root", "`"$(Join-Path $run 'cache')`"", "--log_file", "`"$log`"")
$p = Start-Process -FilePath $Exe -WorkingDirectory $run -PassThru -ArgumentList $gameArgs -WindowStyle Minimized
try { $p.PriorityClass = "BelowNormal" } catch {}
Write-Host "[hometown] $Tag pid $($p.Id)"
$clock = [Diagnostics.Stopwatch]::StartNew()
# Past the title (START once boot loading ends), then the first-run prompts of a new profile.
while ((LastDraws) -lt 85) {
    if ($p.HasExited) { Fail "game exited at boot" }
    if ($clock.Elapsed.TotalSeconds -gt 240) { Fail "no main menu" }
    if ($clock.Elapsed.TotalSeconds -gt 40) { Send @("START") }
    Start-Sleep -Seconds 5
}
Send @("wait 8000", "A", "wait 8000", "A", "wait 8000", "A", "wait 8000", "A", "wait 10000", "A", "wait 8000",
       "shot 01_main_menu", "A", "wait 5000", "A", "wait 8000", "shot 02_teams", "A", "wait 10000", "shot jersey_00",
       "mark jerseys")
$jersey = @()
for ($i = 1; $i -le $Presses; $i++) { $jersey += @($Step, "wait 1500", ("shot jersey_{0:D2}" -f $i)) }
Send ($jersey + @("mark surveyed"))
$end = (Get-Date).AddSeconds(240)
while (-not (LogMatch $log "\[dev-pad\] mark surveyed")) {
    if ($p.HasExited) { Fail "game exited before the jersey survey ended" }
    if ((Get-Date) -gt $end) { Fail "jersey survey never ended" }
    Start-Sleep -Seconds 1
}
Write-Host "[hometown] Select Jerseys surveyed ($Presses presses)"
if ($Pick -lt 0) { $p.Kill(); Write-Host "[hometown] PASS (survey): $run"; exit 0 }
# Back to the first jersey: the list has Presses+1 shots; go round to the pick.
$steps = @(); for ($i = 0; $i -lt $Pick; $i++) { $steps += @($Step, "wait 1200") }
Send (@("B", "wait 6000", "A", "wait 10000", "shot picked_00") + $steps + @("shot picked", "A", "wait 20000", "A",
      "wait 30000", "START", "wait 15000", "A", "wait 2000", "A", "wait 15000", "shot ice_01", "wait 6000",
      "shot ice_02", "wait 6000", "shot ice_03", "wait 6000", "shot ice_04", "mark done"))
$end = (Get-Date).AddSeconds(300)
while (-not (LogMatch $log "\[dev-pad\] mark done")) {
    if ($p.HasExited) { Fail "game exited before the match shots" }
    if ((Get-Date) -gt $end) { Fail "match shots never ended" }
    Start-Sleep -Seconds 1
}
$onIce = (LastDraws) -ge 1000
$p.Kill()
if (-not $onIce) { Fail "not on the ice at the last shot" }
Write-Host "[hometown] PASS: picked jersey $Pick, match shots in $run"

