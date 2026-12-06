# End to end: the game boots on an updated built-in roster (tools/content/roster_update.py) and keeps every roster save working.
# Boots its own light copy (windowed 640x360, lowest settings) of -Exe on -GameRoot (its _mods holds the new roster) with a
# throwaway user data folder, signs a profile in, installs -Save (the community roster save the update came from) as that
# profile's roster save, boots again with NHL_ROSTER_UPGRADE_DUMP and checks:
#   - the log: the save loaded by the sign-in at the size the game reads,
#     not upgraded or set aside as "of another size" (every player's own saves keep loading)
#   - tools/content/verify_roster_update.py: the game holds the new database's rows in every roster table, the new players are on
#     real ids, the loaded save is the save
#   - a screenshot after sign-in (shots\, no "damaged" popup)
# A match on the new roster is scripts\e2e\bench_playnow.ps1 -GameRoot <same> -Classic (documentation/workflows/testing-and-rigs.md).
# Writes out\test-roster-update\results.log, shots\, the dumps. Needs a build with NHL_ROSTER_UPGRADE_DUMP (v0.28.1+).
param([string]$Exe = '',
      [Parameter(Mandatory)][string]$GameRoot,
      [Parameter(Mandatory)][string]$Save,
      [Parameter(Mandatory)][string]$PuckPeak,
      [int]$BootSeconds = 40)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
if (!$Exe) { $Exe = Join-Path $repo 'out\build\win-amd64-vk-ffx\nhllegacy.exe' }
if (Get-Process nhllegacy -ErrorAction SilentlyContinue) { Write-Host 'note: a game copy is open; this test runs its own light copy beside it' }
$db = Join-Path $GameRoot '_mods\db\nhlng.db'
if (!(Test-Path $db)) { throw "$GameRoot has no roster pack database" }
$out = Join-Path $repo 'out\test-roster-update'
$work = Join-Path ([System.IO.Path]::GetTempPath()) ('rinkside-roster-update-' + [guid]::NewGuid().ToString('N'))
$run = Join-Path $work 'run'; $user = Join-Path $work 'user'; $dump = Join-Path $out 'dump'; $shots = Join-Path $out 'shots'
New-Item -ItemType Directory -Force $run, $user, $dump, $shots | Out-Null
Get-ChildItem $shots, $dump -File | Remove-Item -Force
$results = Join-Path $out 'results.log'
"test_roster_update $(Get-Date -Format s) db sha256 $((Get-FileHash $db).Hash.Substring(0, 16)) save $(Split-Path $Save -Leaf)" |
    Set-Content $results
$failures = 0
function Check([bool]$ok, [string]$what) {
    $line = if ($ok) { "ok   $what" } else { $script:failures++; "FAIL $what" }
    Write-Host $line; Add-Content $results $line
}
Get-ChildItem (Split-Path $Exe) -Filter '*.dll' | Copy-Item -Destination $run
Copy-Item $Exe $run
New-Item -ItemType Junction -Path (Join-Path $run 'game') -Target $GameRoot | Out-Null
'0' | Set-Content (Join-Path $user 'language.txt') -NoNewline   # no language picker
@('display_mode=0', 'fullscreen=0', 'window_width=640', 'window_height=360', 'render_1080p=0', 'supersampling=1',
  'anisotropic=0', 'fxaa=0', 'shadow_filter_linear=0', 'ffx_effect=bilinear', 'fps_cap=0') |
    Set-Content (Join-Path $run 'nhl_enhancements.ini') -Encoding ascii

function Boot([string]$tag, [int]$seconds) {
    $pad = Join-Path $work "$tag.pad"
    $lines = @("wait $($BootSeconds * 1000)") + (1..4 | ForEach-Object { 'START 200'; 'wait 3000' })
    for ($i = 1; $i -le [int]($seconds / 5); $i++) { $lines += 'wait 5000'; $lines += "shot $tag-$('{0:D2}' -f $i)" }
    $lines | Set-Content $pad
    $env:NHL_DEV_PAD = $pad
    $env:NHL_ROSTER_UPGRADE_DUMP = $dump
    $p = Start-Process (Join-Path $run 'nhllegacy.exe') -ArgumentList '--user_data_root', "`"$user`"" -WorkingDirectory $run -PassThru
    Start-Sleep -Seconds ($BootSeconds + 15 + $seconds)
    if (!$p.HasExited) { taskkill /T /F /PID $p.Id | Out-Null }
    Start-Sleep 2
    Get-ChildItem $work -Filter "$tag-*.png" | Move-Item -Destination $shots -Force
    return (Get-ChildItem (Join-Path $run 'logs') | Sort-Object LastWriteTime | Select-Object -Last 1).FullName
}

try {
    $null = Boot 'profile' 10
    $profile = Get-ChildItem $user -Directory | Where-Object { $_.Name -match '^[0-9A-F]{16}$' } | Select-Object -First 1
    Check ($null -ne $profile) "a profile signed in ($($profile.Name))"
    & py -3 -I (Join-Path $PSScriptRoot '../content/roster_xbox.py') install $Save $user --name Update | Out-Null
    $file = Get-ChildItem (Join-Path $profile.FullName '454109EC\00000001') -Recurse -File -Filter 'ROSTER *' | Select-Object -First 1
    Check ($null -ne $file) "the community roster save installed ($($file.Length) bytes)"
    $before = $file.Length

    $log = Boot 'load' 30
    $text = Get-Content $log -Raw
    $loaded = [regex]::Match($text, '\[roster\] a roster save loaded \(2456940 bytes, version (\S+)\)')
    Check $loaded.Success "log: the profile's sign-in loaded the save at the game's size (version $($loaded.Groups[1].Value))"
    Check ($text -notmatch 'saved before the 32-team roster|a roster save of another size|could not be exported') "log: the save is this game's (no upgrade, not set aside)"
    Check ((Get-Item $file.FullName).Length -eq $before) "the save file is unchanged ($before bytes)"
    & py -3 -I (Join-Path $PSScriptRoot '../content/verify_roster_update.py') $PuckPeak $db (Join-Path $dump 'current.db') `
        (Join-Path $dump 'loaded.db') $Save 2>&1 |
        ForEach-Object { Add-Content $results "  $_"; Write-Host "  $_"; if ("$_" -match '^FAIL') { $script:failures++ } }
    Check ($LASTEXITCODE -eq 0) "verify_roster_update.py"
    Copy-Item $log (Join-Path $out 'load.log') -Force
}
finally {
    Remove-Item Env:NHL_DEV_PAD, Env:NHL_ROSTER_UPGRADE_DUMP -ErrorAction SilentlyContinue
    Get-Process nhllegacy -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$run*" } | Stop-Process -Force
    if ($env:RINKSIDE_KEEP_TEST) { Write-Host "kept $work" } else {
        (Get-Item (Join-Path $run 'game')).Delete()   # the junction only, not the game folder
        Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
    }
}
Add-Content $results $(if ($failures) { "$failures checks failed" } else { 'all passed' })
if ($failures) { throw "$failures checks failed (see $results)" }
Write-Host "all passed ($results; look at shots\load-*.png: no 'damaged' popup)"
