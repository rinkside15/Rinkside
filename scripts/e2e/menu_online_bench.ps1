# Online menu benchmark: one game copy signed in to local test servers (a fresh match
# server and Blaze server on 127.0.0.1, as scripts/e2e/online_test.ps1 starts them), walking
# the online menus from the main menu with the scripted pad, then
# tools/analysis/menu_press_times.py (press -> screen usable) and tools/analysis/menu_times.py (load bursts).
#
#   powershell -File scripts\e2e\menu_online_bench.ps1 -GameRoot <game> -Dir <runs dir>
#     -Exe <path>       build to measure (default: the optimized build)
#     -Blaze <exe>      Blaze server (default: online\blazeserver's Debug build)
#     -Runs <n>         game launches in a row (default 3), each with fresh servers
#     -Tag <name>       run name prefix (default "online")
#     -FpsCap <n>       NHL_FPS_CAP (default 144)
#     -Commands <file>  dev-pad lines to send at the main menu instead of the route
#     -AtWelcome        send -Commands while the sign-in welcome popup is still up (no
#                       Continue press first): for shots of that popup
#     -Env <k=v,...>    extra environment variables
#
# The route, twice per launch: Leaderboards, back; Online Versus Play (matchmaking),
# back. Each press is marked for menu_press_times.py. Run <Dir>\<tag>-<n>\ holds the game
# log, probe file and shots; <Dir>\online-profile is a profile past its first-run prompts
# (made by the first launch) and <Dir>\cache the shared pipeline cache.
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [Parameter(Mandatory = $true)][string]$Dir,
    [string]$Exe = "out\build\win-amd64-vk-opt\nhllegacy.exe",
    [string]$Blaze = "online\blazeserver\bin\Debug\net8.0\blazeserver.exe",
    [int]$Runs = 3,
    [string]$Tag = "online",
    [int]$FpsCap = 144,
    [string]$Commands = "",
    [switch]$AtWelcome,
    [string]$Env = "",
    [int]$TimeoutSec = 400
)
if (-not $env:NHL_MUTE) { $env:NHL_MUTE = "1" }   # test copies stay silent (NHL_MUTE=0 to hear them)
$ErrorActionPreference = "Stop"
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class MenuOnlineFg {
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
}
'@
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
function Full([string]$p) { if ([IO.Path]::IsPathRooted($p)) { $p } else { Join-Path $repo $p } }
$exePath = Full $Exe
$blazePath = Full $Blaze
foreach ($p in $exePath, $blazePath) { if (-not (Test-Path $p)) { throw "not found: $p" } }
$Dir = [IO.Path]::GetFullPath($Dir)
$srv = Join-Path $Dir "servers"
$profileDir = Join-Path $Dir "online-profile"
New-Item -ItemType Directory -Force (Join-Path $srv "blaze"), (Join-Path $Dir "cache") | Out-Null
$blazeLog = Join-Path $srv "blaze\blaze.log"

$route = @("wait 3000")
for ($r = 0; $r -lt 2; $r++) {
    $route += @("DOWN", "wait 1500", "mark open leaderboards", "A", "wait 7000",
        "mark back leaderboards", "B", "wait 7000",
        "DOWN", "wait 900", "DOWN", "wait 1500", "mark open matchmaking", "A", "wait 7000",
        "mark back matchmaking", "B", "wait 7000",
        "UP", "wait 900", "UP", "wait 900", "UP", "wait 1500")
}
$route += @("shot end")
if ($Commands) { $route = Get-Content $Commands }

function Has([string]$path, [string]$pattern) {
    try { Select-String -Path $path -Pattern $pattern -Quiet -ErrorAction Stop } catch { $false }
}

function RunOnce([string]$name) {
    $run = Join-Path $Dir $name
    if (Test-Path $run) { Remove-Item -Recurse -Force $run }
    New-Item -ItemType Directory -Force $run | Out-Null
    $log = Join-Path $run "game.log"
    $pad = Join-Path $run "pad.txt"
    function Send([string[]]$lines) {
        for ($try = 1; ; $try++) {
            try { Add-Content -Path $pad -Value ($lines -join "`r`n"); return }
            catch { if ($try -ge 20) { throw }; Start-Sleep -Milliseconds 100 }
        }
    }
    function Draws {
        $m = try { Select-String -Path $log -Pattern "draws/frame=(\d+)" -ErrorAction Stop | Select-Object -Last 1 } catch { $null }
        if ($m) { [int]$m.Matches[0].Groups[1].Value } else { 0 }
    }
    function SignedIn { Has $blazeLog "Player1: logged in" }
    $started = @()
    $clock = [Diagnostics.Stopwatch]::StartNew()
    try {
        # 1. Match server and its account (online_test.ps1).
        $db = Join-Path $srv "matchserver.db"
        Remove-Item "$db*", $blazeLog -ErrorAction SilentlyContinue
        $key = "online-test-key"
        $started += Start-Process -FilePath python -PassThru -WindowStyle Minimized -ArgumentList @(
            "-B", "`"$repo\online\matchserver\matchserver.py`"", "--db", "`"$db`"", "--host", "127.0.0.1",
            "--server-key", $key, "--no-discord-bot") `
            -RedirectStandardError (Join-Path $srv "matchserver.log") -RedirectStandardOutput (Join-Path $srv "matchserver.out")
        $api = "http://127.0.0.1:8470"
        for ($i = 0; $i -lt 50; $i++) { try { Invoke-RestMethod "$api/api/modes" -TimeoutSec 2 | Out-Null; break } catch { Start-Sleep -Milliseconds 200 } }
        $account = @{ username = "Player1"; password = "online-test" } | ConvertTo-Json
        Invoke-RestMethod "$api/api/register" -Method Post -ContentType "application/json" -TimeoutSec 5 -Body $account | Out-Null
        $token = (Invoke-RestMethod "$api/api/login" -Method Post -ContentType "application/json" -TimeoutSec 5 -Body $account).token
        # 2. Blaze server reporting to it.
        "CoreServerIp: 127.0.0.1`nZamboniTopology: PeerHosted`nMatchServerUrl: $api`nMatchServerKey: $key`n" |
            Set-Content -Encoding ascii (Join-Path $srv "blaze\zamboni-config.yml")
        $started += Start-Process -FilePath $blazePath -WorkingDirectory (Join-Path $srv "blaze") -PassThru -WindowStyle Minimized `
            -RedirectStandardOutput $blazeLog -RedirectStandardError (Join-Path $srv "blaze\blaze.err.log")
        Start-Sleep -Seconds 3
        # 3. The game (online_local.ps1's copy 1).
        $user = Join-Path $run "user"
        $newProfile = -not (Test-Path $profileDir)
        if ($newProfile) { New-Item -ItemType Directory -Force $user | Out-Null } else { Copy-Item -Recurse $profileDir $user }
        Set-Content -Path $pad -Value ""
        Set-Content -Path (Join-Path (Split-Path $exePath) "nhl_enhancements.ini") -Value "display_mode=0`nfullscreen=0`nfps_cap=$FpsCap"
        $env:NHL_VK_BACKEND = "1"; $env:NHL_ONLINE = "1"; $env:NHL_ONLINE_SERVER = "127.0.0.1"; $env:NHL_ONLINE_IP = "127.0.0.2"
        $env:NHL_ONLINE_TRACE = "0"; $env:NHL_PROFILE_NAME = "Player1"; $env:NHL_ACCOUNT_TOKEN = $token
        $env:NHL_MATCH_SERVER = $api; $env:NHL_ONLINE_TICKET = ""; $env:NHL_INPUT_FOCUS = "0"; $env:NHL_DEV_PAD = $pad
        $env:NHL_LOG_ASSET_OPENS = "1"; $env:NHL_APT_TRACE = "1"; $env:NHL_MENU_PROBE = Join-Path $run "probe.txt"
        $env:NHL_FPS_CAP = "$FpsCap"
        Remove-Item Env:NHL_NETPLAY -ErrorAction SilentlyContinue
        foreach ($kv in ($Env -split "," | Where-Object { $_ })) { $k, $v = $kv -split "=", 2; Set-Item -Path "Env:$k" -Value $v }
        $game = Start-Process -FilePath $exePath -WorkingDirectory $run -PassThru -ArgumentList @(
            "--game_data_root", "`"$GameRoot`"", "--user_data_root", "`"$user`"",
            "--cache_root", "`"$(Join-Path $Dir 'cache')`"", "--log_file", "`"$log`"")
        $started += $game
        Write-Host "[menu-online] $name (pid $($game.Id))"
        # A at the language picker until the legal screen, then START at the title until
        # the menus draw 85+ per frame (otp_match.ps1).
        $last = -9
        while ($true) {
            if ($clock.Elapsed.TotalSeconds -gt $TimeoutSec -or $game.HasExited) { throw "no menu" }
            if (-not (Has $log "\[db-open\] db\\nhlng\.db")) { Send @("A 100") }
            else {
                $d = Draws
                if ($d -ge 85) { break }
                if ($d -ge 55 -and $clock.Elapsed.TotalSeconds - $last -ge 3) { Send @("START"); $last = $clock.Elapsed.TotalSeconds }
            }
            Start-Sleep -Milliseconds 500
        }
        # A new profile stops at its first-run prompts and only then signs in.
        $end = $clock.Elapsed.TotalSeconds + 30
        while ($clock.Elapsed.TotalSeconds -lt $end -and -not (SignedIn)) { Start-Sleep -Milliseconds 500 }
        if (-not (SignedIn)) {
            Send @("A", "wait 8000", "A", "wait 8000", "A", "wait 8000", "A", "wait 10000", "A")
            $end = $clock.Elapsed.TotalSeconds + 90
            while ($clock.Elapsed.TotalSeconds -lt $end -and -not (SignedIn)) { Start-Sleep -Milliseconds 500 }
            if (-not (SignedIn)) { throw "not signed in" }
        }
        # A background window gets throttled presents.
        $game.Refresh()
        if ($game.MainWindowHandle -ne [IntPtr]::Zero) {
            [MenuOnlineFg]::keybd_event(0x12, 0, 0, [UIntPtr]::Zero); [MenuOnlineFg]::keybd_event(0x12, 0, 2, [UIntPtr]::Zero)
            [MenuOnlineFg]::SetForegroundWindow($game.MainWindowHandle) | Out-Null
        }
        # The welcome message (Continue), then the route.
        if ($AtWelcome) { Send (@("wait 8000") + $route + @("mark done")) }
        else { Send (@("wait 8000", "A", "wait 6000", "shot main_menu") + $route + @("mark done")) }
        while (-not $game.HasExited -and $clock.Elapsed.TotalSeconds -lt $TimeoutSec) {
            Start-Sleep -Milliseconds 500
            if (Has $log "\[dev-pad\] mark done") {
                if ($newProfile) { Copy-Item -Recurse $user $profileDir }
                return $true
            }
        }
        Write-Host "[menu-online] FAILED: route not done within $TimeoutSec s"
        return $false
    } catch {
        Write-Host "[menu-online] FAILED: $_"
        return $false
    } finally {
        foreach ($p in $started) { if ($p -and -not $p.HasExited) { $p.Kill(); $p.WaitForExit(10000) | Out-Null } }
    }
}

$done = @()
for ($i = 1; $i -le $Runs; $i++) {
    if (RunOnce "$Tag-$i") { $done += Join-Path $Dir "$Tag-$i\game.log" }
}
if ($done.Count -and -not $Commands) {
    python -B (Join-Path $repo "tools\analysis\menu_press_times.py") @done
    python -B (Join-Path $repo "tools\analysis\menu_times.py") @done
}
