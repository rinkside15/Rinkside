# End to end: a roster saved before the 32-team roster (v0.28) loads again (offline/rosters/roster_upgrade.h).
# Boots the game on a throwaway user data folder, signs a profile in, installs the old roster save
# (tools/content/roster_xbox.py; default tools/content/data/player_gear.SYS-DATA, a community roster on the pre-32-team
# layout), boots again with NHL_ROSTER_UPGRADE_DUMP and checks:
#   - the log: the save upgraded at boot, then loaded by the profile's sign-in ("a roster save loaded")
#   - the save file is the size the game reads now, the original is in roster-backups
#   - no "damaged" popup: a screenshot after sign-in (shots\, look at it) and the load line
#   - tools/content/verify_roster_upgrade.py on the dumped rosters (layout, CRCs, calendars, the player's rows,
#     Seattle / Vegas / farm clubs, the game's load keeps it)
# Writes out\test-old-roster-upgrade\results.log and shots\. Needs: a game build that has the upgrade
# (-Exe), a game folder with the 32-team roster (_mods\db\teams32.txt; -GameRoot), a Puck Peak checkout
# (-PuckPeak, for the verifier's parser). It runs its own copy (windowed 640x360, lowest settings), beside any open game.
# PWHL game folder (game/pwhl.md): -SaveSize 2697804. With -Pwhl the save is one of the current layout (a 2,456,984-byte
# RosterFile, -Save) that the PWHL converter rewrites ("[pwhl] ... converted"); the 32-team verifier is skipped.
param([Parameter(Mandatory)][string]$Exe,
      [Parameter(Mandatory)][string]$GameRoot,
      [Parameter(Mandatory)][string]$PuckPeak,
      [string]$Save = '',
      [int]$SaveSize = 2456984,   # the roster save size the game reads (2697804 on the PWHL roster)
      [switch]$Pwhl,
      [int]$BootSeconds = 40)
$ErrorActionPreference = 'Stop'
if (!$Save) { $Save = Join-Path $PSScriptRoot '..\content\data\player_gear.SYS-DATA' }
if (Get-Process nhllegacy -ErrorAction SilentlyContinue) { Write-Host 'note: a game copy is open; this test runs its own light copy beside it' }
if (!(Test-Path (Join-Path $GameRoot '_mods\db\teams32.txt'))) { throw "$GameRoot has no 32-team roster" }
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$out = Join-Path $repo 'out\test-old-roster-upgrade'
$work = Join-Path ([System.IO.Path]::GetTempPath()) ('rinkside-roster-upgrade-' + [guid]::NewGuid().ToString('N'))
$run = Join-Path $work 'run'; $user = Join-Path $work 'user'; $dump = Join-Path $work 'dump'; $shots = Join-Path $out 'shots'
New-Item -ItemType Directory -Force $run, $user, $dump, $shots | Out-Null
Get-ChildItem $shots -File | Remove-Item -Force
$results = Join-Path $out 'results.log'
"test_old_roster_upgrade $(Get-Date -Format s) save $(Split-Path $Save -Leaf)" | Set-Content $results
$failures = 0
function Check([bool]$ok, [string]$what) {
    $line = if ($ok) { "ok   $what" } else { $script:failures++; "FAIL $what" }
    Write-Host $line; Add-Content $results $line
}
# the build beside a junction to the game folder (the exe reads game\ next to it)
Get-ChildItem (Split-Path $Exe) -Filter '*.dll' | Copy-Item -Destination $run
Copy-Item $Exe $run
New-Item -ItemType Junction -Path (Join-Path $run 'game') -Target $GameRoot | Out-Null
'0' | Set-Content (Join-Path $user 'language.txt') -NoNewline   # no language picker
# light on the PC: a small window, 720p, no extra filtering, the game's own frame pacing
@('display_mode=0', 'fullscreen=0', 'window_width=640', 'window_height=360', 'render_1080p=0', 'supersampling=1',
  'anisotropic=0', 'fxaa=0', 'shadow_filter_linear=0', 'ffx_effect=bilinear', 'fps_cap=0') |
    Set-Content (Join-Path $run 'nhl_enhancements.ini') -Encoding ascii

# Boots, presses START until a profile signs in, takes a shot every 5 s; returns that run's log.
function Boot([string]$tag, [int]$seconds) {
    $pad = Join-Path $work "$tag.pad"
    $lines = @("wait $($BootSeconds * 1000)") + (1..4 | ForEach-Object { 'START 200'; 'wait 3000' })
    for ($i = 1; $i -le [int]($seconds / 5); $i++) { $lines += 'wait 5000'; $lines += "shot $tag-$('{0:D2}' -f $i)" }
    $lines | Set-Content $pad
    $env:NHL_DEV_PAD = $pad
    $env:NHL_ROSTER_UPGRADE_DUMP = $dump
    $before = @(Get-ChildItem (Join-Path $run 'logs') -ErrorAction SilentlyContinue).Count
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
    & py -3 -I (Join-Path $PSScriptRoot '../content/roster_xbox.py') install $Save $user --name OldRoster | Out-Null
    $file = Get-ChildItem (Join-Path $profile.FullName '454109EC\00000001') -Recurse -File -Filter 'ROSTER *' | Select-Object -First 1
    Check ($null -ne $file) "the old roster save installed ($($file.Length) bytes)"
    $before = $file.Length

    $log = Boot 'upgrade' 30
    $text = Get-Content $log -Raw
    $up = if ($Pwhl) { [regex]::Match($text, '\[pwhl\] (ROSTER \d+): converted to the PWHL layout \((\d+) -> (\d+) bytes()') }
          else { [regex]::Match($text, '\[roster\] (ROSTER \d+): saved before the 32-team roster, upgraded \((\d+) -> (\d+) bytes; ([^;]+);') }
    Check $up.Success "log: upgraded at boot ($($up.Groups[4].Value))"
    Check ($text -match "\[roster\] a roster save loaded \($($SaveSize - 44) bytes") "log: the profile's sign-in loaded it"
    Check ($text -notmatch 'could not be upgraded|could not be compressed|could not be written|converter cannot read|could not be converted') "log: no upgrade failure"
    $after = (Get-Item $file.FullName).Length
    Check ($after -eq $SaveSize -and $before -ne $after) "the save is now the size the game reads ($before -> $after bytes)"
    Check (Test-Path (Join-Path $user "$(if ($Pwhl) { 'save-backups' } else { 'roster-backups' })\$($profile.Name)\$($file.Name)")) "the original is kept"
    $name = $up.Groups[1].Value
    if (!$Pwhl) {
    & py -3 -I (Join-Path $PSScriptRoot '../content/verify_roster_upgrade.py') $PuckPeak (Join-Path $dump "$name.old.db") `
        (Join-Path $dump "$name.upgraded.db") (Join-Path $dump 'loaded.db') (Join-Path $dump 'current.db') 2>&1 |
        ForEach-Object { Add-Content $results "  $_"; Write-Host "  $_"; if ("$_" -match '^FAIL') { $script:failures++ } }
    Check ($LASTEXITCODE -eq 0) "verify_roster_upgrade.py"
    }

    $log2 = Boot 'again' 10
    $text2 = Get-Content $log2 -Raw
    Check ($text2 -notmatch 'saved before the 32-team roster|\[pwhl\] ROSTER' -and $text2 -match 'a roster save loaded') "next boot: loaded as it is, no second upgrade"
}
finally {
    Remove-Item Env:NHL_DEV_PAD, Env:NHL_ROSTER_UPGRADE_DUMP -ErrorAction SilentlyContinue
    if (Get-Process nhllegacy -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$run*" }) {
        Get-Process nhllegacy | Where-Object { $_.Path -like "$run*" } | Stop-Process -Force
    }
    Get-ChildItem (Join-Path $run 'logs') -ErrorAction SilentlyContinue | Copy-Item -Destination $out -Force
    if ($env:RINKSIDE_KEEP_TEST) { Write-Host "kept $work" } else {
        (Get-Item (Join-Path $run 'game')).Delete()   # the junction only, not the game folder
        Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
    }
}
Add-Content $results $(if ($failures) { "$failures checks failed" } else { 'all passed' })
if ($failures) { throw "$failures checks failed (see $results)" }
Write-Host "all passed ($results; look at shots\upgrade-*.png: no 'damaged' popup)"
