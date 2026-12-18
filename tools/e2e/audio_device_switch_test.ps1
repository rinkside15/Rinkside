# E2E: the game survives Windows changing the default playback device while it plays sound.
# Prod crash cluster (7 players, 0.32.10-0.33.2): access violation on SDL's audio device thread
# ("SDLAudioP*") a few seconds after the game logged XamVoiceSetMicArrayIdleUsers, i.e. an audio
# endpoint came or went (a controller with a speaker/headset jack, a headset, a Bluetooth device).
# This rig flips the default render endpoint (IPolicyConfig, no admin) between the PC's active
# outputs every -SwitchMs for -Seconds while the game runs its menus, then checks the game is still
# alive and wrote no crash report. The original default device is restored at the end.
#   powershell -ExecutionPolicy Bypass -File tools\e2e\audio_device_switch_test.ps1 -GameRoot <game> -Dir <run dir> [-Exe <nhllegacy.exe>]
# Writes <Dir>\result.txt, switches.txt and game.log. Light copy (640x360, 1x).
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [Parameter(Mandatory = $true)][string]$Dir,
    [string]$Exe = "C:\Users\vezin\Downloads\RinksideGameFile\nhllegacy.exe",
    [int]$BootSec = 35,
    [int]$Seconds = 90,
    [int]$SwitchMs = 700,
    # Remove: also take the device the game plays on away (disable it, then enable it again),
    # the path of a controller/headset being unplugged. -RemoveName picks it (a substring of
    # the endpoint's friendly name; default: Steam's virtual speakers, harmless to disable).
    [switch]$Remove,
    [string]$RemoveName = "Steam Streaming Speakers"
)
$ErrorActionPreference = "Stop"
if (-not (Test-Path $Exe)) { throw "build not found: $Exe" }
New-Item -ItemType Directory -Force $Dir | Out-Null
$Dir = (Resolve-Path $Dir).Path
$cache = Join-Path $Dir "cache"; $user = Join-Path $Dir "user"; $log = Join-Path $Dir "game.log"
Remove-Item -Recurse -Force $cache, $user, $log -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $cache, $user | Out-Null

Add-Type @'
using System; using System.Collections.Generic; using System.Runtime.InteropServices;
[ComImport, Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IMMDeviceEnumerator {
  int EnumAudioEndpoints(int dataFlow, int stateMask, out IMMDeviceCollection devices);
  int GetDefaultAudioEndpoint(int dataFlow, int role, out IMMDevice endpoint);
}
[ComImport, Guid("0BD7A1BE-7A1A-44DB-8397-CC5392387B5E"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IMMDeviceCollection { int GetCount(out int count); int Item(int index, out IMMDevice device); }
[ComImport, Guid("D666063F-1587-4E43-81F1-B948E807363F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IMMDevice { int Activate(ref Guid iid, int ctx, IntPtr p, [MarshalAs(UnmanagedType.IUnknown)] out object o); int OpenPropertyStore(int a, out IntPtr s); int GetId([MarshalAs(UnmanagedType.LPWStr)] out string id); }
[ComImport, Guid("F8679F50-850A-41CF-9C72-430F290290C8"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IPolicyConfig {
  int GetMixFormat(); int GetDeviceFormat(); int ResetDeviceFormat(); int SetDeviceFormat();
  int GetProcessingPeriod(); int SetProcessingPeriod(); int GetShareMode(); int SetShareMode();
  int GetPropertyValue(); int SetPropertyValue();
  int SetDefaultEndpoint([MarshalAs(UnmanagedType.LPWStr)] string id, int role);
  int SetEndpointVisibility([MarshalAs(UnmanagedType.LPWStr)] string id, int visible);
}
[ComImport, Guid("77AA99A0-1BD6-484F-8BC7-2C654C9A9B6F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IAudioSessionManager2 { int GetAudioSessionControl(); int GetSimpleAudioVolume(); int GetSessionEnumerator(out IAudioSessionEnumerator e); }
[ComImport, Guid("E2F5BB11-0570-40CA-ACDD-3AA01277DEE8"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IAudioSessionEnumerator { int GetCount(out int n); int GetSession(int i, out IAudioSessionControl2 s); }
[ComImport, Guid("bfb7ff88-7239-4fc9-8fa2-07c950be9c6d"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IAudioSessionControl2 {
  int GetState(out int state); int GetDisplayName(out IntPtr n); int SetDisplayName(); int GetIconPath(out IntPtr p); int SetIconPath();
  int GetGroupingParam(out Guid g); int SetGroupingParam(); int RegisterAudioSessionNotification(); int UnregisterAudioSessionNotification();
  int GetSessionIdentifier(out IntPtr s); int GetSessionInstanceIdentifier(out IntPtr s); int GetProcessId(out uint pid);
}
[ComImport, Guid("C02216F6-8C67-4B5B-9D00-D008E73E0064"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IAudioMeterInformation { int GetPeakValue(out float peak); }
[ComImport, Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")] class MMDeviceEnumeratorCom {}
[ComImport, Guid("870AF99C-171D-4F9E-AF0D-E63DF40C2BC9")] class PolicyConfigCom {}
public static class AudioSwitch {
  public static List<string> Outputs() {
    var e = (IMMDeviceEnumerator)new MMDeviceEnumeratorCom(); IMMDeviceCollection c; e.EnumAudioEndpoints(0, 1, out c);
    int n; c.GetCount(out n); var l = new List<string>();
    for (int i = 0; i < n; i++) { IMMDevice d; c.Item(i, out d); string id; d.GetId(out id); l.Add(id); }
    return l;
  }
  public static string Default() {
    var e = (IMMDeviceEnumerator)new MMDeviceEnumeratorCom(); IMMDevice d; e.GetDefaultAudioEndpoint(0, 0, out d);
    string id; d.GetId(out id); return id;
  }
  // Disable (0) or enable (1) an endpoint like the Sound control panel does: the device
  // disappears for every app (DEVICE_STATE_DISABLED), as when a headset is unplugged.
  public static int Visible(string id, int on) { return ((IPolicyConfig)new PolicyConfigCom()).SetEndpointVisibility(id, on); }
  public static string Name(string id) {
    var e = (IMMDeviceEnumerator)new MMDeviceEnumeratorCom(); IMMDeviceCollection c; e.EnumAudioEndpoints(0, 0xF, out c);
    int n; c.GetCount(out n);
    for (int i = 0; i < n; i++) { IMMDevice d; c.Item(i, out d); string x; d.GetId(out x); if (x == id) return x; }
    return null;
  }
  // The loudest peak of `pid`'s audio sessions on the default output right now; -1 when
  // the process has no active session there (its sound isn't reaching the device).
  public static float Peak(uint pid) {
    var e = (IMMDeviceEnumerator)new MMDeviceEnumeratorCom(); IMMDevice d; e.GetDefaultAudioEndpoint(0, 0, out d);
    var iid = typeof(IAudioSessionManager2).GUID; object o; d.Activate(ref iid, 1, IntPtr.Zero, out o);
    IAudioSessionEnumerator se; ((IAudioSessionManager2)o).GetSessionEnumerator(out se);
    int n; se.GetCount(out n); float best = -1;
    for (int i = 0; i < n; i++) {
      IAudioSessionControl2 c; se.GetSession(i, out c); uint p; c.GetProcessId(out p); int st; c.GetState(out st);
      if (p != pid || st != 1) continue;
      float v; ((IAudioMeterInformation)c).GetPeakValue(out v); if (v > best) best = v;
    }
    return best;
  }
  public static void Set(string id) {
    var p = (IPolicyConfig)new PolicyConfigCom();
    for (int role = 0; role < 3; role++) p.SetDefaultEndpoint(id, role);
  }
}
'@

$results = @()
function Step([string]$name, [bool]$ok, [string]$detail = "") {
    $script:results += "$(if ($ok) {'PASS'} else {'FAIL'})  $name$(if ($detail) { ": $detail" })"
    Write-Host "[audio-switch] $($script:results[-1])"
}
$outputs = [AudioSwitch]::Outputs()
$victim = $null
if ($Remove) {
    $ep = Get-PnpDevice -Class AudioEndpoint -PresentOnly | Where-Object { $_.FriendlyName -like "*$RemoveName*" -and $_.Status -eq 'OK' } | Select-Object -First 1
    if (-not $ep) { throw "no active playback endpoint named like '$RemoveName'" }
    # PnP instance id SWD\MMDEVAPI\{0.0.0.00000000}.{guid} -> endpoint id {0.0.0.00000000}.{guid}
    $victim = ($ep.InstanceId -split '\\')[-1].ToLower()
    $victim = ($outputs | Where-Object { $_.ToLower() -eq $victim } | Select-Object -First 1)
    if (-not $victim) { throw "endpoint '$($ep.FriendlyName)' is not an active output" }
    $results += "INFO  remove mode: $($ep.FriendlyName) $victim"
}
$original = [AudioSwitch]::Default()
if ($outputs.Count -lt 2) { throw "needs at least two active playback devices (found $($outputs.Count))" }
$results += "INFO  $($outputs.Count) active outputs; default at start $original"

$env:NHL_VK_BACKEND = "1"; $env:NHL_VK_WINDOW = "640x360"; $env:NHL_VK_SS = "1"
Remove-Item Env:NHL_DEV_PAD -ErrorAction SilentlyContinue
$crashBefore = @(Get-ChildItem $user -Recurse -Filter "crash_*.txt" -ErrorAction SilentlyContinue).Count
$p = Start-Process -FilePath $Exe -WorkingDirectory $Dir -PassThru -ArgumentList @(
    "--game_data_root", "`"$GameRoot`"", "--user_data_root", "`"$user`"",
    "--cache_root", "`"$cache`"", "--log_file", "`"$log`"")
try { $p.PriorityClass = 'BelowNormal' } catch {}
$switches = 0
try {
    Start-Sleep $BootSec
    Step "the game booted to its menus" (-not $p.HasExited)
    $basePeak = -1.0
    foreach ($k in 1..30) { try { $basePeak = [Math]::Max($basePeak, [AudioSwitch]::Peak([uint32]$p.Id)) } catch {}; Start-Sleep -Milliseconds 100 }
    $results += "INFO  sound before any change: peak {0:N4}" -f $basePeak
    $sw = [Diagnostics.Stopwatch]::StartNew(); $i = 0
    $trace = @()
    while ($sw.Elapsed.TotalSeconds -lt $Seconds -and -not $p.HasExited) {
        if ($Remove) {
            # The game plays on the victim, which then disappears and comes back.
            try {
                [AudioSwitch]::Set($victim); $trace += "{0,7:N1}s default -> victim" -f $sw.Elapsed.TotalSeconds
                Start-Sleep -Milliseconds $SwitchMs
                $r = [AudioSwitch]::Visible($victim, 0); $switches++; $trace += "{0,7:N1}s victim disabled (hr {1})" -f $sw.Elapsed.TotalSeconds, $r
                Start-Sleep -Milliseconds $SwitchMs
                $r = [AudioSwitch]::Visible($victim, 1); $trace += "{0,7:N1}s victim enabled (hr {1})" -f $sw.Elapsed.TotalSeconds, $r
                Start-Sleep -Milliseconds $SwitchMs
            } catch { $trace += "remove step failed: $_" }
            continue
        }
        $id = $outputs[$i % $outputs.Count]; $i++
        try { [AudioSwitch]::Set($id); $switches++; $trace += "{0,7:N1}s {1}" -f $sw.Elapsed.TotalSeconds, $id } catch { $trace += "set failed: $_" }
        Start-Sleep -Milliseconds $SwitchMs
    }
    $trace | Set-Content (Join-Path $Dir "switches.txt")
    Start-Sleep 5
    $alive = -not $p.HasExited
    Step "the game is still running after $switches $(if ($Remove) {'device removals'} else {'default-device changes'})" $alive $(if (-not $alive) { "exit code $($p.ExitCode)" })
    # Sound still reaches the default device after the changes: the game's audio session on it
    # is active and its peak meter moves (menu music), sampled for 3 s.
    $peak = -1.0
    if ($alive) { foreach ($k in 1..30) { try { $peak = [Math]::Max($peak, [AudioSwitch]::Peak([uint32]$p.Id)) } catch {}; Start-Sleep -Milliseconds 100 } }
    if ($basePeak -le 0.0001) { $results += "INFO  the menu was silent before the changes too: the sound check is not conclusive" }
    Step "game sound still reaches the default output" ($peak -gt 0.0001 -or $basePeak -le 0.0001) $(if ($peak -lt 0) { "no active audio session for the game on the default device" } else { "peak {0:N4}" -f $peak })
    $crashes = @(Get-ChildItem $user, $Dir -Recurse -Filter "crash_*.txt" -ErrorAction SilentlyContinue)
    Step "no crash report written" ($crashes.Count -eq $crashBefore) (($crashes | ForEach-Object Name) -join ", ")
    if ($crashes) {
        $c = Get-Content $crashes[0].FullName -TotalCount 25
        $results += "INFO  crash: " + (($c | Select-String "exception|thread name") -join " | ")
    }
} finally {
    if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit(10000) | Out-Null }
    if ($victim) { try { [AudioSwitch]::Visible($victim, 1) | Out-Null } catch {} }
    try { [AudioSwitch]::Set($original) } catch {}
    Remove-Item Env:NHL_VK_WINDOW, Env:NHL_VK_SS -ErrorAction SilentlyContinue
}
$results += "INFO  default restored to $([AudioSwitch]::Default())"
$results += "RESULT $(if ($results -match '^FAIL') { 'FAIL' } else { 'PASS' })"
$results | Set-Content (Join-Path $Dir "result.txt")
$results | Select-Object -Last 3 | ForEach-Object { Write-Host "[audio-switch] $_" }
exit $(if ($results[-1] -eq 'RESULT PASS') { 0 } else { 1 })
