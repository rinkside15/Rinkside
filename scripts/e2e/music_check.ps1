# One game copy, offline: boot to the main menu and record what it plays (the soundtrack check).
# Drives the copy with the scripted pad (shared/diagnostics/dev_pad.cpp), records the game's own mix
# (NHL_MIX_DUMP, shared/diagnostics/audio_probe.cpp) for -Seconds at the main menu, then checks:
#   - the copy stays up;
#   - it opened the music bank it should (with a _mods\audio\music bank: the _mods one);
#   - the menu has music: the mix is not silent in most 5 s windows.
# Writes <Out>\summary.txt (PASS/FAIL per check), <Out>\menu_music.wav (a 30 s 48 kHz stereo
# clip of the menu to listen to), the log and screenshots.
#
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\music_check.ps1 -Out <dir> -GameRoot <game>
#   -Exe <path>      game program, relative to the repo (default: the dev build)
#   -GameRoot <dir>  game files (absolute)
#   -Seconds <n>     seconds recorded at the main menu, and of play with -Match (default 60)
#   -Match           then an offline Play Now game: the loading screen's loop must come from the
#                    bank it should and make sound (loading_loop.wav); match.wav is the play
param(
    [Parameter(Mandatory = $true)][string]$Out,
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [int]$Seconds = 60,
    [switch]$Match
)
if (-not $env:NHL_MUTE) { $env:NHL_MUTE = "1" }   # test copies stay silent (NHL_MUTE=0 to hear them)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
. (Join-Path $PSScriptRoot "logscan.ps1")
$dir = Join-Path $repo "out\music-check"
New-Item -ItemType Directory -Force $Out, (Join-Path $dir "user"), (Join-Path $dir "cache") | Out-Null
$log = Join-Path $dir "nhllegacy.log"
$pad = Join-Path $dir "pad.txt"
$wav = Join-Path $dir "mix.wav"
Remove-Item $log, $wav, (Join-Path $dir "*.png") -ErrorAction SilentlyContinue
Set-Content -Encoding ascii $pad ""
$summary = Join-Path $Out "summary.txt"
Set-Content $summary ("music_check.ps1 at {0:yyyy-MM-dd HH:mm:ss}, exe {1}, game {2}" -f (Get-Date), $Exe, $GameRoot)
$clock = [Diagnostics.Stopwatch]::StartNew()
function Say([string]$s) { $l = "[music-check {0,4}s] {1}" -f [int]$clock.Elapsed.TotalSeconds, $s; Write-Host $l; Add-Content $summary $l }
$verdicts = @()
function Verdict([string]$what, $pass, [string]$detail = "") {
    $script:verdicts += "{0} {1}{2}" -f $(if ([bool]$pass) { "PASS" } else { "FAIL" }), $what, $(if ($detail) { ": $detail" } else { "" })
}
function Send([string[]]$lines) {
    $bytes = [Text.Encoding]::ASCII.GetBytes(($lines -join "`r`n") + "`r`n")
    for ($try = 1; ; $try++) {
        try { $fs = [IO.File]::Open($pad, "Append", "Write", "ReadWrite, Delete"); try { $fs.Write($bytes, 0, $bytes.Length) } finally { $fs.Dispose() }; return }
        catch { if ($try -ge 20) { throw }; Start-Sleep -Milliseconds 100 }
    }
}
function LogText { try { $fs = [IO.File]::Open($log, "Open", "Read", "ReadWrite, Delete"); try { (New-Object IO.StreamReader $fs).ReadToEnd() } finally { $fs.Dispose() } } catch { "" } }
function Draws { $m = LogMatch $log "draws/frame=(\d+)" -Last; if ($m) { [int]$m.Groups[1].Value } else { 0 } }

$env:NHL_VK_BACKEND = "1"
$env:NHL_DEV_PAD = $pad
$env:NHL_FPS_CAP = "60"
$env:NHL_FAST_BOOT = "4"
$env:NHL_LOG_ASSET_OPENS = "1"
$env:NHL_APT_TRACE = "1"
$env:NHL_MIX_DUMP = $wav
$env:NHL_VK_FULLSCREEN = "0"   # light: a small window (scripts\e2e\online_local.ps1 NHL_TEST_LIGHT)
$env:NHL_VK_WINDOW = "640x360"
$env:NHL_VK_SS = "1"
foreach ($k in "NHL_ONLINE", "NHL_ONLINE_SERVER", "NHL_NETPLAY", "NHL_PROBE") { Remove-Item "Env:$k" -ErrorAction SilentlyContinue }
$ok = $false
$game = $null
$menuEnd = 0; $loadAt = 0; $loadEnd = 0; $matchEnd = 0
try {
    $game = Start-Process -FilePath (Join-Path $repo $Exe) -WorkingDirectory $dir -PassThru -ArgumentList @(
        "--game_data_root", "`"$GameRoot`"", "--user_data_root", "`"$(Join-Path $dir 'user')`"",
        "--cache_root", "`"$(Join-Path $dir 'cache')`"", "--log_file", "`"$log`"")
    try { $game.PriorityClass = "BelowNormal" } catch { }
    Say "started"
    # A through the language picker and legal screens until the title (PRESS START) shows, then
    # START until the menus start their music (the game opens the music bank right after START),
    # then A through the boot popups.
    $end = $clock.Elapsed.TotalSeconds + 180; $last = -9
    while ($true) {
        if ($game.HasExited) { throw "the game exited" }
        if ($clock.Elapsed.TotalSeconds -ge $end) { Send @("shot p_99_stuck"); Start-Sleep 2; throw "no menu music after 180 s" }
        $text = LogText
        if ($text -match "\[asset-open\] \S*music_samples\.sbs") { break }
        if ($text -notmatch "\[asset-open\] \S*03_pressstart\.big") { Send @("A 100") }
        elseif ($clock.Elapsed.TotalSeconds - $last -ge 3) { Send @("START"); $last = $clock.Elapsed.TotalSeconds }
        Start-Sleep -Milliseconds 1500
    }
    Say "past the title: the music bank is open"
    Send @("wait 4000", "A", "wait 4000", "A")
    Start-Sleep -Seconds 9
    Say "menus"
    $menuAt = (Get-Item $wav -ErrorAction SilentlyContinue).Length
    Start-Sleep -Seconds $Seconds
    Send @("shot p_menu"); Start-Sleep 2
    $script:menuEnd = (Get-Item $wav).Length
    if ($Match) {
        # Play > Play Now > teams > jerseys > Advance (A each), the loading screen (its loop plays),
        # START at the lineups, A through the intro, then -Seconds of CPU play.
        $end = $clock.Elapsed.TotalSeconds + 150
        while ((LogText) -notmatch "\[asset-open\] \S*loadloop\d+\.abk") {
            if ($game.HasExited -or $clock.Elapsed.TotalSeconds -ge $end) { Send @("shot p_99_stuck"); Start-Sleep 2; throw "no match loading" }
            Send @("A"); Start-Sleep -Milliseconds 1500
        }
        Say "match loading"
        $script:loadAt = (Get-Item $wav).Length
        $end = $clock.Elapsed.TotalSeconds + 150
        # The loading screen runs until the starting lineups show; START there starts the game.
        while ((LogText) -notmatch "subscreenstartinglineup\.big") {
            if ($game.HasExited -or $clock.Elapsed.TotalSeconds -ge $end) { Send @("shot p_99_stuck"); Start-Sleep 2; throw "no starting lineups" }
            Start-Sleep -Milliseconds 1000
        }
        $script:loadEnd = (Get-Item $wav).Length
        Say "starting lineups"
        $end = $clock.Elapsed.TotalSeconds + 120
        while ((Draws) -lt 1000) {   # gameplay draws 1000+ a frame, the menus a few hundred
            if ($game.HasExited -or $clock.Elapsed.TotalSeconds -ge $end) { Send @("shot p_99_stuck"); Start-Sleep 2; throw "no gameplay" }
            Send @("START", "wait 1500", "A"); Start-Sleep -Seconds 3
        }
        Say "gameplay"
        Start-Sleep -Seconds $Seconds
        Send @("shot p_match"); Start-Sleep 2
        $script:matchEnd = (Get-Item $wav).Length
    }
    $ok = -not $game.HasExited
    Verdict "the copy stays up" $ok
} catch {
    Say "stopped: $_"
} finally {
    if ($game -and -not $game.HasExited) { Stop-Process -Id $game.Id -Force -ErrorAction SilentlyContinue }
    Start-Sleep 2
    Copy-Item $log $Out -ErrorAction SilentlyContinue
    Get-ChildItem (Join-Path $dir "p_*.png") -ErrorAction SilentlyContinue | Move-Item -Destination $Out -Force
}
if ($ok) {
    # The music bank it opened: the loose tree logs every open (NHL_LOG_ASSET_OPENS).
    $mods = Test-Path (Join-Path $GameRoot "_mods\audio\music\music_samples.sbs")
    $want = (Get-Item (Join-Path $GameRoot $(if ($mods) { "_mods" } else { "_compiled" }) | Join-Path -ChildPath "audio\music\music_samples.sbs")).Length
    $open = LogMatch (Join-Path $Out "nhllegacy.log") "\[asset-open\] \S*music_samples\.sbs \((\d+) bytes\)"
    Verdict "the music bank opened is the $(if ($mods) { '_mods' } else { "game's own" }) one ($want bytes)" ($open -and [int64]$open.Groups[1].Value -eq $want) $(if ($open) { $open.Value } else { "never opened" })
    # Loudness of the menu part of the mix, per 5 s window, and a 30 s stereo clip.
    $report = py -I (Join-Path $repo "tools\content\mix_loudness.py") $wav (Join-Path $Out "menu_music.wav") --from-bytes $menuAt --to-bytes $menuEnd
    $report | Add-Content $summary
    $line = $report | Select-String -Pattern "^music windows: (\d+)/(\d+)" | Select-Object -First 1
    $music = $line -and [int]$line.Matches[0].Groups[1].Value * 2 -ge [int]$line.Matches[0].Groups[2].Value
    Verdict "the main menu has music (most 5 s windows above -45 dBFS)" $music $(if ($line) { $line.Line })
    if ($Match) {
        # The loading screen's loop: the bank it opened (the _mods one when there is one) and sound.
        $loops = @([regex]::Matches((Get-Content (Join-Path $Out "nhllegacy.log") -Raw), "\[asset-open\] \S*(loadloop\d+\.abk) \((\d+) bytes\)"))
        $loopOk = $loops.Count -gt 0
        foreach ($l in $loops) {
            $root = if (Test-Path (Join-Path $GameRoot "_mods\audio\sfx\$($l.Groups[1].Value)")) { "_mods" } else { "_compiled" }
            $size = (Get-Item (Join-Path $GameRoot "$root\audio\sfx\$($l.Groups[1].Value)")).Length
            if ([int64]$l.Groups[2].Value -ne $size) { $loopOk = $false }
        }
        Verdict "the loading loop opened is the $(if (Test-Path (Join-Path $GameRoot '_mods\audio\sfx')) { '_mods' } else { "game's own" }) one" $loopOk (($loops | ForEach-Object { $_.Value }) -join "; ")
        $load = py -I (Join-Path $repo "tools\content\mix_loudness.py") $wav (Join-Path $Out "loading_loop.wav") --from-bytes $loadAt --to-bytes $loadEnd --window 2
        "loading screen:" | Add-Content $summary; $load | Add-Content $summary
        $line = $load | Select-String -Pattern "^music windows: (\d+)/(\d+)" | Select-Object -First 1
        Verdict "the loading screen has sound (half its 2 s windows above -45 dBFS)" ($line -and [int]$line.Matches[0].Groups[1].Value * 2 -ge [int]$line.Matches[0].Groups[2].Value) $(if ($line) { $line.Line })
        $play = py -I (Join-Path $repo "tools\content\mix_loudness.py") $wav (Join-Path $Out "match.wav") --from-bytes $loadEnd --to-bytes $matchEnd
        "match:" | Add-Content $summary; $play | Add-Content $summary
    }
}
Verdict "run completed" $ok
$pass = @($verdicts | Where-Object { $_ -like "FAIL*" }).Count -eq 0
Add-Content $summary (@("", "result: $(if ($pass) { 'PASS' } else { 'FAIL' }) in $([int]$clock.Elapsed.TotalSeconds) s") + $verdicts)
Write-Host "[music-check] result: $(if ($pass) { 'PASS' } else { 'FAIL' }) ($summary)"
if (-not $pass) { exit 1 }
