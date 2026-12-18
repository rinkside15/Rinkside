# Fantasy draft in a 32-team offline league (2026-12-04 reports; tools/codegen/gmc32_sites.py stage FD,
# documentation/investigations/2026-12-04/index.md). Makes a new offline Season league on the installed 32-team
# roster with Fantasy Draft on, lets the CPU draft for every team, and checks:
#   - the draft object was made for 32 teams ("[fantasy-draft] object ...: 32 teams");
#   - NHL_TEST_FANTASY_CANARY=1: the tables' old room in the object was never written ("... intact" when the
#     object is destroyed; "changed" names the first byte an old-place write hit);
#   - no crash / hang (the Rig.psm1 watchdogs) and the league reaches its save screen.
#
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\fantasy_draft_check.ps1 [-Exe <build>] [-GameRoot <dir>]
#     -Profile <dir>   profile template (default out\menu-latency\profile-template)
#     -Teams <n>       the draft's team count to expect (default 32; 30 on a roster without the 32-team mod)
#     -Rows <n>        rows down the quick settings screen to the Fantasy Draft row (default 8; see -Explore)
#     -Explore         only walk to the quick settings screen and take a shot of each row (to find -Rows)
#     -Baseline        a build without offline/franchise/fantasy_draft_check.cpp (a release before the fix): no object /
#                      canary checks, only "the draft ends and the league is made without a crash"
#     -Env <a=b;c=d>   extra NHL_* variables
#     -Out <dir>       run folder (default out\fantasy-draft\<time>)
#
# Ways it can fail, listed before it was written (AGENTS.md):
#   1  a menu press is dropped: each step waits for its screen and presses again
#   2  the Fantasy Draft row is not where -Rows says: the row's shot is kept (fd-row.png) and the draft screen
#      must come; with no draft the run fails "no fantasy draft"
#   3  the draft needs the user to pick: the rig presses the board's Sim Fantasy Draft (Y) and answers Yes (UP, A) (on
#      the Draft Order only A: Y swaps teams there) until the draft ends, saying each new screen with a shot
#   4  a crash / hang in the draft (the reports): the watchdogs fail the run with the crash report
#   5  a team drafts more than its block holds (45 skaters, 12 goalies): the set-up line "[fantasy-draft] test: ...
#      teams' blocks" is checked (a misread position quota once gave one team 32 goalies)
param(
    [string]$GameRoot = "",
    [string]$Exe = "",
    [string]$Profile = "",
    [string]$Env = "",
    [string]$Out = "",
    [int]$Rows = 8,
    [int]$Teams = 32,
    [switch]$Explore,
    [switch]$Baseline,
    [int]$Budget = 900
)
if (-not $env:NHL_MUTE) { $env:NHL_MUTE = "1" }
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
Import-Module (Join-Path $PSScriptRoot "rig\Rig.psm1") -Force -DisableNameChecking
function Full([string]$p) { if (-not $p) { return "" }; if ([IO.Path]::IsPathRooted($p)) { $p } else { Join-Path $repo $p } }
if (-not $Exe) { $Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe" }
$Exe = Full $Exe
if (-not $GameRoot) { $GameRoot = Join-Path $env:USERPROFILE "Downloads\RinksideGameFile\game" }
$GameRoot = Full $GameRoot
if (-not $Profile) { $Profile = "out\menu-latency\profile-template" }
$Profile = Full $Profile
if (-not $Out) { $Out = "out\fantasy-draft\{0}" -f (Get-Date -Format "yyyyMMdd-HHmmss") }
$Out = Full $Out

$game = $null
Start-Rig -Name fantasy-draft -Out $Out -Exe $Exe -Budget $Budget -OnStuck { if ($game) { $null = Save-RigShot $game "stuck" } }
$vars = @{ NHL_TEST_FANTASY_CANARY = "1"; NHL_APT_TRACE = "1" }
foreach ($kv in ($Env -split ';' | Where-Object { $_ })) { $a = $kv -split '=', 2; $vars[$a[0]] = $a[1] }

function Screen { Get-RigScreen $game.Log }
function Press([string[]]$keys, [int]$gap = 700) { foreach ($k in $keys) { Send-Pad $game.Pad @($k); Start-Sleep -Milliseconds $gap } }
function WaitScreen([string]$pattern, [int]$sec) {
    $end = (Get-RigSeconds) + $sec
    while ((Get-RigSeconds) -lt $end) { Assert-RigHealthy; if ((Screen) -match $pattern) { return $true }; Start-Sleep -Milliseconds 300 }
    $false
}
function LogText { Get-Content $game.Log -Raw -ErrorAction SilentlyContinue }

$failure = ""
try {
    $game = Start-RigGame -Exe $Exe -GameRoot $GameRoot -Dir (Join-Path $Out "game") -Profile $Profile -Name "Player1" `
        -QuietSec 240 -FrozenSec 150 -Env $vars
    Wait-RigMainMenu $game 240
    # Play > Career > Season > New (as scripts/e2e/bagm_rights_check.ps1 -Mode Season).
    $entered = $false
    for ($try = 1; $try -le 3 -and -not $entered; $try++) {
        Pause-Rig 4
        Press @("A") 1500
        Press @("DOWN", "DOWN", "DOWN", "DOWN") 700
        Press @("A") 1500
        Press @("DOWN", "DOWN") 700
        Press @("A") 2500
        Press @("A") 1000   # New
        $entered = WaitScreen 'misc/gameSettings' 10
        if (-not $entered) { Say "try $try did not reach Season (screen '$(Screen)')"; Press @("A", "B", "B", "B", "B") 1500 }
    }
    Verdict "reached Season's quick settings" $entered (Screen)
    if (-not $entered) { throw "Season not reached" }
    Pause-Rig 3
    $null = Save-RigShot $game "settings-00"
    if ($Explore) {
        for ($i = 1; $i -le 16; $i++) { Send-Pad $game.Pad @("LY -32767 250"); Start-Sleep -Milliseconds 900; $null = Save-RigShot $game ("settings-{0:D2}" -f $i) }
        throw "explore only"
    }
    if ($Rows -lt 0) { throw "-Rows not given (run -Explore first)" }
    # This screen's list reads the left stick, not the d-pad.
    for ($i = 0; $i -lt $Rows; $i++) { Send-Pad $game.Pad @("LY -32767 250"); Start-Sleep -Milliseconds 900 }
    Send-Pad $game.Pad @("LX 32767 250"); Start-Sleep -Milliseconds 1200
    $null = Save-RigShot $game "fd-row"
    # Season's Select Team: LEFT puts the user's controller on a team, A begins.
    $t = @{ next = 0 }
    Until "Season's Select Team" 60 {
        if ((Screen) -match 'gmsSelectTeam') { return $true }
        if ((Get-RigSeconds) -ge $t.next) { Send-Pad $game.Pad @("A"); $t.next = (Get-RigSeconds) + 4 }
        $false
    }
    Pause-Rig 3
    for ($try = 1; $try -le 3 -and (Screen) -match 'gmsSelectTeam'; $try++) {
        Press @("LEFT") 2000
        Press @("A") 4000
        if ((Screen) -match 'gmsSelectTeam') { Press @("A") 1500 }
    }
    # The draft: wait for the object, then keep pressing through the draft screens (the screen's auto draft) and
    # any popup until the league's save screen.
    if ($Baseline) {
        Until "the Draft Order" 120 { (Screen) -match 'draftOrder' }
    } else {
        Until "fantasy draft made" 120 { (LogText) -match '\[fantasy-draft\] object' }
        $m = [regex]::Match((LogText), '\[fantasy-draft\] object ([0-9A-F]+): (\d+) teams')
        Verdict "fantasy draft object for $Teams teams" ($m.Success -and $m.Groups[2].Value -eq "$Teams") $m.Value
    }
    $t = @{ next = 0; shot = 0; n = 0; last = ""; simmed = $false }
    Until "draft done (save screen)" ($Budget - 300) {
        $sc = Screen
        if ($sc -match 'saveload/save|SALARY_POPUP') { return $true }
        if ($sc -ne $t.last) { Say "screen: $sc"; $t.last = $sc; $t.shot = 0 }
        if ((Get-RigSeconds) -ge $t.shot) { $t.n++; $null = Save-RigShot $game ("draft-{0:D2}" -f $t.n); $t.shot = (Get-RigSeconds) + 30 }
        if ((Get-RigSeconds) -ge $t.next) {
            # Draft Order: A (Advance). The draft board: Y (Sim Fantasy Draft); its "sim the rest?" popup has No
            # first: UP to Yes, then A.
            # Once the sim is confirmed the draft ends and the board has only Advance (A).
            if ($sc -match '^popup' -and -not $t.simmed) { Send-Pad $game.Pad @("UP"); Start-Sleep -Milliseconds 600; Send-Pad $game.Pad @("A"); $t.simmed = $true; Say "sim the rest: Yes" }
            elseif ($sc -match 'draftOrder' -or $t.simmed) { Send-Pad $game.Pad @("A") }
            else { Send-Pad $game.Pad @("Y") }
            $t.next = (Get-RigSeconds) + 3
        }
        $false
    }
    $null = Save-RigShot $game "after-draft"
    if ((Screen) -match 'SALARY_POPUP') { Press @("UP") 800; Press @("A") 1000 }
    Until "league save screen" 120 { (Screen) -match 'saveload/save' }
    Verdict "the draft ended and the league reached its save screen" $true (Screen)
    if ($Baseline) { throw "baseline done" }
    # Each team's drafted skaters / goalies fit its block (45 / 12): a team over that wrote the next team's counts.
    $bl = [regex]::Match((LogText), '\[fantasy-draft\] test: (\d+) teams. blocks: most skaters (\d+), most goalies (\d+), goalies in all (\d+)')
    Verdict "each team's draft fits its block (skaters <= 45, goalies <= 12, some goalies)" ($bl.Success -and [int]$bl.Groups[2].Value -le 45 -and [int]$bl.Groups[3].Value -le 12 -and [int]$bl.Groups[4].Value -gt 0) $bl.Value
    # Leaving to the main menu destroys the draft object: the canary check runs then.
    for ($i = 0; $i -lt 6 -and (LogText) -notmatch '\[fantasy-draft\] test: old table room of [0-9A-F]+ (intact|changed)'; $i++) {
        Press @("B") 2500
    }
    $c = [regex]::Match((LogText), '\[fantasy-draft\] test: old table room of [0-9A-F]+ (intact|changed[^\r\n]*)')
    Verdict "the tables' old room was never written (canary)" ($c.Success -and $c.Groups[1].Value -eq "intact") $c.Value
} catch {
    if ("$_" -ne "explore only" -and "$_" -ne "baseline done") { $failure = "$_"; Say "FAILED: $failure" }
} finally {
    if ($game) { $null = Save-RigShot $game "end"; Stop-RigGame $game }
}
Complete-Rig -Failure $failure
