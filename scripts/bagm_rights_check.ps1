# Be a GM rights check (player reports 2026-11-27, docs/bagm-32-teams.md "AHL players' NHL rights"): makes a new
# offline Be a GM league on the installed roster, saves it before any day is played, and compares every player
# with an NHL team's rights in the roster with the league (tools/verify_bagm_rights.py): an AHL club's players keep
# their NHL team's rights and contracts, unsigned prospects with no club are in the league with their rights.
#
#   powershell -ExecutionPolicy Bypass -File scripts\bagm_rights_check.ps1 [-Exe <build>] [-GameRoot <dir>]
#     -Exe <path>      build (default: the dev build out\build\win-amd64-vk-ffx\nhllegacy.exe)
#     -GameRoot <dir>  game files (default %USERPROFILE%\Downloads\RinksideGameFile\game); the roster compared is
#                      its _mods\db (or _compiled\db without one)
#     -Profile <dir>   profile template (default out\menu-latency\profile-template)
#     -Env <a=b;c=d>   extra NHL_* variables (probes)
#     -Out <dir>       run folder (default out\bagm-rights\<time>)
#     -Hold <s>        keep the game open that long after the save (to look at the league by hand)
#
# Artifacts: game\ (game.log, the save under user\, screenshots), rights.txt / rights.json (the verifier's report),
# summary.txt, result.json.
#
# Ways this check can fail, listed before it was written (AGENTS.md):
#   1  a menu press is dropped (menus just opened take no input for a moment): each step waits for its screen
#      (the ActionScript trace) and goes back to the main menu and tries again, three times, before failing
#   2  the Career list is not where it was: the walk is by screen names, a wrong screen fails with a screenshot
#   3  the salary cap question does not come (a roster where every team is under the cap): the walk takes the
#      save screen as well
#   4  the save is not written (no storage): FAIL "no save", never a check of an old save (a fresh profile)
#   5  the league is not set up when saved (an empty league): the verifier fails under 2,000 league players
#   6  the game crashes / hangs while making the league: the Rig.psm1 watchdogs fail the run
param(
    [string]$GameRoot = "",
    [string]$Exe = "",
    [string]$Profile = "",
    [string]$Env = "",
    [string]$Out = "",
    [int]$Budget = 600,
    [int]$Hold = 0
)
$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
Import-Module (Join-Path $PSScriptRoot "rig\Rig.psm1") -Force -DisableNameChecking
function Full([string]$p) { if (-not $p) { return "" }; if ([IO.Path]::IsPathRooted($p)) { $p } else { Join-Path $repo $p } }
if (-not $Exe) { $Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe" }
$Exe = Full $Exe
if (-not $GameRoot) { $GameRoot = Join-Path $env:USERPROFILE "Downloads\RinksideGameFile\game" }
if (-not $Profile) { $Profile = "out\menu-latency\profile-template" }
$Profile = Full $Profile
if (-not $Out) { $Out = "out\bagm-rights\{0}" -f (Get-Date -Format "yyyyMMdd-HHmmss") }
$Out = Full $Out
$db = Join-Path $GameRoot "_mods\db"
if (-not (Test-Path (Join-Path $db "nhlng.db"))) { $db = Join-Path $GameRoot "_compiled\db" }

$game = $null
Start-Rig -Name bagm-rights -Out $Out -Exe $Exe -Budget ($Budget + $Hold) -OnStuck { if ($game) { $null = Save-RigShot $game "stuck" } }
$vars = @{}
foreach ($kv in ($Env -split ';' | Where-Object { $_ })) { $a = $kv -split '=', 2; $vars[$a[0]] = $a[1] }

function Screen { Get-RigScreen $game.Log }
function Press([string[]]$keys, [int]$gap = 700) { foreach ($k in $keys) { Send-Pad $game.Pad @($k); Start-Sleep -Milliseconds $gap } }
# Presses A every few seconds until the screen matches (a press on a screen still opening is dropped).
function Advance([string]$what, [string]$pattern, [int]$sec = 40) {
    $t = @{ next = (Get-RigSeconds) + 2 }
    Until $what $sec {
        if ((Screen) -match $pattern) { return $true }
        if ((Get-RigSeconds) -ge $t.next) { Send-Pad $game.Pad @("A"); $t.next = (Get-RigSeconds) + 4 }
        $false
    }
}
function WaitScreen([string]$pattern, [int]$sec) {
    $end = (Get-RigSeconds) + $sec
    while ((Get-RigSeconds) -lt $end) { Assert-RigHealthy; if ((Screen) -match $pattern) { return $true }; Start-Sleep -Milliseconds 300 }
    $false
}

$failure = ""; $reachedMenu = $false
try {
    $game = Start-RigGame -Exe $Exe -GameRoot $GameRoot -Dir (Join-Path $Out "game") -Profile $Profile -Name "Player1" `
        -QuietSec 180 -FrozenSec 120 -Env $vars
    Wait-RigMainMenu $game 240
    $reachedMenu = $true
    # Play > Career > Be a GM Mode > New. The main menu, Play and Career are lists of one screen (no trace of
    # their own): a press each, slowly, then the mode's entry screen says it worked.
    $entered = $false
    for ($try = 1; $try -le 3 -and -not $entered; $try++) {
        Pause-Rig 4
        Press @("A") 1500
        Press @("DOWN", "DOWN", "DOWN", "DOWN") 700
        Press @("A") 1500
        Press @("DOWN") 700
        Press @("A") 2500
        Press @("A") 1000   # New
        $entered = WaitScreen 'dynasty/modeEntry|misc/gameSettings' 10
        if (-not $entered) {
            Say "try $try did not reach Be a GM (screen '$(Screen)'), back to the main menu"
            $null = Save-RigShot $game "walk-$try"
            Press @("A", "B", "B", "B", "B") 1500
        }
    }
    Verdict "reached Be a GM's set-up" $entered (Screen)
    if (-not $entered) { throw "Be a GM not reached" }
    Until "quick settings" 20 { (Screen) -match 'misc/gameSettings' }
    Advance "Select Team" 'SelectTeamScreen'
    Pause-Rig 2
    $null = Save-RigShot $game "select-team"
    Advance "salary cap question or save screen" 'SALARY_POPUP|saveload/save' 60
    if ((Screen) -match 'SALARY_POPUP') { Press @("UP") 800; Press @("A") 1000 }   # No - play with the cap off
    Until "league made (save screen)" 180 { (Screen) -match 'saveload/save' }
    # Create new Be A GM, then the keyboard's Done (START) keeps the offered name; a dropped press is tried again.
    $found = @{ save = $null }
    $look = { Get-ChildItem -Path $game.User -Recurse -File -Filter "DYNASTY*" -ErrorAction SilentlyContinue |
        Where-Object { $_.Extension -ne ".header" -and $_.Length -gt 100000 } | Select-Object -First 1 }
    for ($try = 1; $try -le 4 -and -not $found.save; $try++) {
        Pause-Rig 3
        if ((Screen) -match 'saveload/save') { Press @("A") 3000 }
        Press @("START") 1000
        $end = (Get-RigSeconds) + 40
        while (-not $found.save -and (Get-RigSeconds) -lt $end) { Assert-RigHealthy; $found.save = & $look; Start-Sleep -Milliseconds 500 }
        if (-not $found.save) { $null = Save-RigShot $game "save-$try"; Say "save try ${try}: no save yet (screen '$(Screen)')" }
    }
    if (-not $found.save) { throw "no save written" }
    Say "save written: $($found.save.Name)"
    $save = $found.save
    Pause-Rig 5   # the save file is written in pieces
    $null = Save-RigShot $game "saved"
    if ($Hold -gt 0) { Say "holding the game open for $Hold s (pad file $($game.Pad))"; Pause-Rig $Hold }
    Stop-RigGame $game
    $py = (Get-Command py -ErrorAction SilentlyContinue).Source
    if (-not $py) { $py = (Get-Command python -ErrorAction Stop).Source }
    $txt = Join-Path $Out "rights.txt"
    $p = Start-Process $py -ArgumentList "`"$(Join-Path $repo 'tools\verify_bagm_rights.py')`" --save `"$($save.FullName)`" --db `"$db\nhlng.db`" --meta `"$db\nhlng-meta.xml`" --out `"$txt`" --json `"$(Join-Path $Out 'rights.json')`"" `
        -Wait -PassThru -NoNewWindow -RedirectStandardOutput (Join-Path $Out "verify-stdout.txt") -RedirectStandardError (Join-Path $Out "verify-stderr.txt")
    Say ((Get-Content $txt -ErrorAction SilentlyContinue | Select-Object -Last 2) -join " | ")
    Verdict "every player keeps his NHL team's rights (tools/verify_bagm_rights.py)" ($p.ExitCode -eq 0) "see rights.txt"
    Set-RigInfo "artifacts" @("rights.txt", "rights.json", "game/game.log")
} catch {
    $failure = $_.Exception.Message
} finally {
    if ($game) { Stop-RigGame $game }
}
Set-RigInfo "scenario" "bagm-rights"
$setup = $failure -and -not $reachedMenu -and $failure -match '^(no .* after \d+ s|build not found|game files not found|profile template not found|game-run lock)'
$code = if ($failure -and $setup) { Complete-Rig -Failure $failure -Setup } elseif ($failure) { Complete-Rig -Failure $failure } else { Complete-Rig }
exit $code
