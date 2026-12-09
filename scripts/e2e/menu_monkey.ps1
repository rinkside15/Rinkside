# Menu monkey (documentation/workflows/rig-test-plan.md item 6.1): boots one offline copy and presses
# seeded random buttons through the front end, steered toward the screens it has seen least, with
# the crash / hang / frozen-picture watchdogs of scripts\e2e\rig\Rig.psm1 on every press. Players find
# most crashes on menu paths no scripted rig walks (Versus team select, GM free agents, the GM
# Connected draft, a 32-team league); this walks paths nobody scripted.
#
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\menu_monkey.ps1 -GameRoot <game> -Profile <template>
#     -Exe <path>      build (default: the dev build out\build\win-amd64-vk-ffx\nhllegacy.exe)
#     -Seed <n>        the press sequence (default 1); the same seed makes the same choices
#     -Steps <n>       presses before a PASS (default 300)
#     -Minutes <n>     or stop after this long (0 = no limit; the -Budget still applies)
#     -MatchSec <n>    seconds a match the monkey wandered into may run before a reboot (default 90)
#     -Replay <file>   replay a presses.txt from an earlier run instead of choosing presses
#     -Out <dir>       run folder (default out\monkey\s<seed>-<time>)
#     -Blocklist <f>   screens to back out of (default scripts\e2e\rig\monkey_blocklist.txt)
#
# Artifacts in -Out: summary.txt and result.json (Rig.psm1), presses.txt (every press and pause as
# it was sent: -Replay input), coverage.json (screens reached, visits and presses on each, boots,
# matches, quits), repro.txt on a failure (seed, step, screen, the last presses, the commands to
# rerun), crashes\ (the crash reports), boot-<n>\ (each boot's game.log, pad file, shots).
#
# Ways this rig can fail, listed before it was written (AGENTS.md), and what it does:
#   1  the game crashes (crash file, [FATAL], non-zero exit): FAIL with the seed, the step, the
#      screen and the last presses (repro.txt); the presses so far are a -Replay script
#   2  the game hangs (log silent) or the picture freezes: the Rig.psm1 watchdogs fail it the same way
#   3  the game quits on purpose (an Exit Game item, exit code 0, no crash file, no [FATAL]): not a
#      bug; logged as a quit, the game rebooted from the template and the walk goes on
#   4  the monkey wanders into a match: presses go on (gameplay input is worth testing too), but
#      after -MatchSec the game is rebooted so the run keeps testing menus
#   5  a screen swallows every press (a waiting box, a screen with no way back): after 30 presses
#      on one screen, B twice then START; after 3 such escapes, a reboot. Not a failure: what the
#      rig cannot tell from a bug is left to the watchdogs (crash, hang, frozen picture)
#   6  a blocked screen (online flows, which wait on servers this rig does not start): the
#      blocklist's escape button at once, a reboot after 5 tries
#   7  the screen name comes from the screen manager's trace (Get-RigScreen in Rig.psm1): a panel that
#      changes without a screen change (tabs, carousels) counts as the same screen
#   8  the boot never reaches the main menu: FAIL as a setup failure (exit 2) with a screenshot,
#      since no press was made yet
#   9  presses must not depend on wall-clock timing to choose: one Random from -Seed picks button
#      and pause; screen-driven escapes and reboots are written to presses.txt, so -Replay follows
#      the same path even where the game was slower or faster (timing of the game itself can still
#      differ: a replay that does not crash again is reported as such, not as a pass of the bug)
#  10  the profile template is changed by the run: never, each boot copies it (Start-RigGame)
param(
    [string]$GameRoot = "",
    [string]$Exe = "",
    [string]$Profile = "",
    [int]$Seed = 1,
    [int]$Steps = 300,
    [double]$Minutes = 0,
    [int]$MatchSec = 90,
    [string]$Replay = "",
    [string]$Out = "",
    [string]$Blocklist = "",
    [int]$Budget = 0
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
Import-Module (Join-Path $PSScriptRoot "rig\Rig.psm1") -Force -DisableNameChecking
function Full([string]$p) { if (-not $p) { return "" }; if ([IO.Path]::IsPathRooted($p)) { $p } else { Join-Path $repo $p } }
if (-not $Exe) { $Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe" }
$Exe = Full $Exe
if (-not $GameRoot) { $GameRoot = Join-Path $env:USERPROFILE "Downloads\RinksideGameFile\game" }
if (-not $Profile) { $Profile = Join-Path $repo "out\menu-latency\profile-template" }
$Profile = Full $Profile
if (-not $Blocklist) { $Blocklist = Join-Path $PSScriptRoot "rig\monkey_blocklist.txt" }
if (-not $Out) { $Out = Join-Path $repo ("out\monkey\s{0}-{1}" -f $Seed, (Get-Date -Format "yyyyMMdd-HHmmss")) }
$Out = Full $Out
if (-not $Budget) { $Budget = if ($Minutes -gt 0) { [int]($Minutes * 60) + 300 } else { [Math]::Max(600, $Steps * 4 + 300) } }

# The weights: menus are mostly moved through with the stick/d-pad and A; B is raised on screens
# already seen a lot, which pushes the walk toward new ones.
$buttons = @(
    @("A", 26), @("DOWN", 18), @("UP", 13), @("LEFT", 8), @("RIGHT", 8), @("B", 8),
    @("X", 3), @("Y", 3), @("LB", 3), @("RB", 3), @("LT", 1), @("RT", 1), @("START", 2), @("BACK", 1)
)
$block = @()
if (Test-Path $Blocklist) {
    foreach ($line in Get-Content $Blocklist) {
        $t = $line.Trim()
        if (-not $t -or $t.StartsWith("#")) { continue }
        $parts = $t -split "\s+"
        $block += , @($parts[0], $(if ($parts.Count -gt 1) { $parts[1] } else { "B" }))
    }
}
function Blocked([string]$screen) {
    foreach ($b in $block) { if ($screen -match $b[0]) { return $b[1] } }
    if ($sinks.Contains($screen) -and $rng.Next(100) -lt 85) { return "B" }
    $null
}
# Sinks: the last menu screens before a match started. Mostly A on them starts another match,
# so after the first, the walk backs out of them 85% of the time and spends its presses elsewhere.
$sinks = New-Object Collections.Generic.HashSet[string]
$trail = New-Object Collections.Generic.List[string]   # screens since the last match, newest last
function Mark-Sinks {
    $n = 0
    for ($i = $trail.Count - 1; $i -ge 0 -and $n -lt 2; $i--) {
        $s = $trail[$i]
        if ($s -match 'loading|blank|^popup:' ) { continue }
        if ($sinks.Add($s)) { Say "sink (leads into a match): $s" }
        $n++
    }
    $trail.Clear()
}

$rng = New-Object Random $Seed
$replayLines = @()
if ($Replay) { $replayLines = @(Get-Content (Full $Replay) | Where-Object { $_.Trim() }) }
$presses = Join-Path $Out "presses.txt"
$coverage = [ordered]@{}
$stats = [ordered]@{ seed = $Seed; steps = 0; boots = 0; quits = 0; matches = 0; escapes = 0; reboots = 0; blocked = 0 }
$recent = New-Object Collections.Generic.Queue[string]
$game = $null
$screen = ""
$onScreen = 0      # presses since the screen last changed
$escapes = 0       # escapes on this screen
$blockedTries = 0
$matchSince = -1.0

function Record([string]$line) {
    Add-Content -Path $presses -Value $line -Encoding ascii
    $recent.Enqueue("[$($stats.steps)] $screen : $line")
    while ($recent.Count -gt 25) { $null = $recent.Dequeue() }
}
function Boot([string]$why) {
    if ($game) { Stop-RigGame $game }
    $stats.boots++
    if ($stats.boots -gt 1) { $stats.reboots++; Record "#boot $why" }
    $dir = Join-Path $Out "boot-$($stats.boots)"
    $script:game = Start-RigGame -Exe $Exe -GameRoot $GameRoot -Dir $dir -Profile $Profile -Name "boot$($stats.boots)" -QuitOk `
        -Cache (Join-Path $Out "cache")
    Wait-RigMainMenu $game 240
    Pause-Rig 4   # the menu's own intro animation takes no input
    $script:screen = Get-RigScreen $game.Log
    $script:onScreen = 0; $script:escapes = 0; $script:blockedTries = 0; $script:matchSince = -1.0
    Seen $screen
}
function Seen([string]$s) {
    if (-not $s) { return }
    if (-not $coverage.Contains($s)) { $coverage[$s] = [ordered]@{ visits = 0; presses = 0; first_step = $stats.steps }; Say "new screen: $s" }
    $coverage[$s].visits++
}
# The front end's own asserts ([ACTIONSCRIPT_ASSERT], NHL_APT_TRACE) over every boot, with counts.
# Not failures (retail logs some on every boot), but a new one after a change is worth a look.
function Get-Asserts {
    $counts = @{}
    foreach ($f in Get-ChildItem $Out -Filter game.log -Recurse -ErrorAction SilentlyContinue) {
        foreach ($m in Select-String -Path $f.FullName -Pattern '\[ACTIONSCRIPT_ASSERT\] (.*)$' -ErrorAction SilentlyContinue) {
            $k = $m.Matches[0].Groups[1].Value.Trim()
            if ($k.Length -gt 200) { $k = $k.Substring(0, 200) }
            $counts[$k] = 1 + [int]$counts[$k]
        }
    }
    $sorted = [ordered]@{}
    foreach ($k in ($counts.Keys | Sort-Object { -$counts[$_] })) { $sorted[$k] = $counts[$k] }
    $sorted
}
function Save-Coverage([switch]$Final) {
    $doc = [ordered]@{ stats = $stats; screens = $coverage }
    if ($Final) { $doc["asserts"] = Get-Asserts }
    [IO.File]::WriteAllText((Join-Path $Out "coverage.json"), ($doc | ConvertTo-Json -Depth 5), (New-Object Text.UTF8Encoding $false))
}
function Pick {
    $visits = if ($screen -and $coverage.Contains($screen)) { $coverage[$screen].visits } else { 0 }
    $bBoost = [int][Math]::Min(20, $visits)   # up to +20 weight for B on a well-worn screen
    $total = 0
    foreach ($b in $buttons) { $total += $b[1] + $(if ($b[0] -eq "B") { $bBoost } else { 0 }) }
    $r = $rng.Next($total)
    foreach ($b in $buttons) {
        $r -= $b[1] + $(if ($b[0] -eq "B") { $bBoost } else { 0 })
        if ($r -lt 0) { return $b[0] }
    }
    "A"
}
# Presses one button and waits, recording both; the watchdogs run through the wait.
function Press([string]$button, [int]$ms) {
    Send-Pad $game.Pad @($button)
    Record $button
    Record "wait $ms"
    if ($screen -and $coverage.Contains($screen)) { $coverage[$screen].presses++ }
    Pause-Rig ($ms / 1000.0)
}
# The copy is gone: a quit (exit 0, nothing in the crash folder or the log) is rebooted, anything
# else fails the run.
function Exited {
    if (-not $game -or -not $game.Process.HasExited) { return $false }
    Start-Sleep -Seconds 3   # the crash handler may still be writing its file
    $code = try { $game.Process.ExitCode } catch { -1 }
    Remove-RigCopy $game.Name
    $p = @(Get-RigProblems)
    if ($p.Count) { throw ($p -join "; ") }
    if ($code -ne 0) { throw "$($game.Name) exited (code $code)" }
    $stats.quits++
    Say "the game quit on screen '$screen' (exit 0): rebooting"
    $true
}

Start-Rig -Name menu-monkey -Out $Out -Exe $Exe -Budget $Budget -Seed "$Seed" -OnStuck {
    if ($game) { $null = Save-RigShot $game "stuck" }
}
Set-Content -Path $presses -Value @("# menu_monkey.ps1 seed $Seed$(if ($Replay) { " replay of $Replay" })") -Encoding ascii
$code = 1
$failure = ""
$booted = $false
try {
    Boot "start"
    $booted = $true
    Verdict "boot reached the main menu" $true
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $ri = 0
    while ($true) {
        if ($Replay) { if ($ri -ge $replayLines.Count) { break } }
        elseif ($stats.steps -ge $Steps) { break }
        if ($Minutes -gt 0 -and $clock.Elapsed.TotalMinutes -ge $Minutes) { break }
        if (Exited) { Boot "quit"; continue }

        $now = Get-RigScreen $game.Log
        if ($now -and $now -ne $screen) { $screen = $now; $onScreen = 0; $escapes = 0; $blockedTries = 0; Seen $screen; $trail.Add($screen) }
        $inMatch = (Get-RigDraws $game.Log) -ge 1000
        if ($inMatch -and $matchSince -lt 0) { $matchSince = (Get-RigSeconds); $stats.matches++; Say "in a match (from '$screen')"; Mark-Sinks }
        if (-not $inMatch) { $matchSince = -1.0 }

        if ($Replay) {
            $line = $replayLines[$ri++]
            if ($line.StartsWith("#boot")) { Boot ($line.Substring(5).Trim()); continue }
            if ($line.StartsWith("#")) { continue }
            if ($line -match '^wait (\d+)') { Record $line; Pause-Rig ([int]$Matches[1] / 1000.0); continue }
            $stats.steps++
            Send-Pad $game.Pad @($line); Record $line
            if ($screen -and $coverage.Contains($screen)) { $coverage[$screen].presses++ }
            continue
        }

        # The choices below come from the game's state, so each is written to presses.txt as a
        # press or a #boot line: a replay repeats the decision, not the reasoning.
        if ($matchSince -ge 0 -and (Get-RigSeconds) - $matchSince -ge $MatchSec) { Boot "match cap"; continue }
        $esc = Blocked $screen
        if ($esc -and -not $inMatch) {
            if (++$blockedTries -gt 5) { $stats.blocked++; Boot "blocked screen $screen"; continue }
            $stats.steps++
            Press $esc 1500
            continue
        }
        if ($onScreen -ge 30 -and -not $inMatch) {
            if (++$escapes -gt 3) { Boot "stuck on $screen"; continue }
            $stats.escapes++
            Say "escape $escapes from '$screen'"
            $onScreen = 0
            foreach ($b in @("B", "B", "START")) { $stats.steps++; Press $b 900 }
            continue
        }
        $button = Pick
        $ms = 250 + $rng.Next(900)
        $stats.steps++; $onScreen++
        try { Press $button $ms }
        catch { if ($game.Process.HasExited -and (Exited)) { Boot "quit"; continue }; throw }
        if ($stats.steps % 50 -eq 0) {
            Save-Coverage
            Say ("step {0}: {1} screens, screen '{2}'" -f $stats.steps, $coverage.Count, $screen)
        }
    }
    if (Exited) { }   # a quit on the very last press is still a quit, not a pass of nothing
    Verdict "no crash, hang or frozen picture in $($stats.steps) presses" $true
    Stop-RigGame $game
} catch {
    $failure = $_.Exception.Message
} finally {
    if ($game -and $failure) { $null = Save-RigShot $game "failure" }
    if ($game) { Stop-RigGame $game }
    Save-Coverage -Final
    Set-RigInfo "scenario" "menu-monkey"
    Set-RigInfo "coverage" ([ordered]@{ screens = $coverage.Count; asserts = @((Get-Asserts).Keys).Count; steps = $stats.steps; boots = $stats.boots; quits = $stats.quits; matches = $stats.matches })
    Set-RigInfo "artifacts" @("presses.txt", "coverage.json")
    if ($failure) {
        $rerunSeed = "powershell -ExecutionPolicy Bypass -File scripts\e2e\menu_monkey.ps1 -Seed $Seed -Steps $Steps -Exe `"$Exe`" -GameRoot `"$GameRoot`" -Profile `"$Profile`""
        $rerunReplay = "powershell -ExecutionPolicy Bypass -File scripts\e2e\menu_monkey.ps1 -Replay `"$presses`" -Exe `"$Exe`" -GameRoot `"$GameRoot`" -Profile `"$Profile`""
        $repro = @("menu monkey failure", "seed: $Seed", "step: $($stats.steps)", "screen: $screen", "failure: $failure", "",
            "last presses (step, screen, press):") + @($recent.ToArray()) + @("", "rerun the same seed:", "  $rerunSeed",
            "replay exactly these presses:", "  $rerunReplay")
        Set-Content -Path (Join-Path $Out "repro.txt") -Value $repro -Encoding utf8
        Set-RigInfo "repro" $rerunReplay
        Set-RigInfo "artifacts" @("presses.txt", "coverage.json", "repro.txt")
    }
    # Setup (exit 2) only when the first boot timed out or a file was missing: a crash, [FATAL] or
    # hang on the way to the menu is a bug like any other.
    $setup = -not $booted -and ($failure -match '^(no .* after \d+ s|build not found|game files not found|profile template not found|game-run lock)')
    $code = if ($failure -and $setup) { Complete-Rig -Failure $failure -Setup } elseif ($failure) { Complete-Rig -Failure $failure } else { Complete-Rig }
}
Write-Host ("[menu-monkey] {0} screens, {1} presses, {2} boots, {3} quits, {4} matches: {5}" -f $coverage.Count, $stats.steps, $stats.boots, $stats.quits, $stats.matches, (Join-Path $Out "coverage.json"))
exit $code
