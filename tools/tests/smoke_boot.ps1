# Boot smoke test: launch an installed/built nhllegacy.exe (no arguments -
# exercises the exe-relative game/ default), screenshot the window after the
# boot wait, then kill it. Usage: smoke_boot.ps1 -Exe <path> [-BootWait 45]
# The window is found by enumerating the process's top-level windows (visible, at least 400 px
# wide), retried through the boot wait: Process.MainWindowHandle can name another of its windows.
param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [int]$BootWait = 45,
    [string]$Tag = "smoke"
)
$out = $env:TEMP
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System; using System.Runtime.InteropServices;
public class W2 {
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
  public struct RECT { public int L, T, R, B; }
  public delegate bool EnumProc(IntPtr h, IntPtr param);
  [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc f, IntPtr param);
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
  public static IntPtr Find(int pid) {
    IntPtr found = IntPtr.Zero;
    EnumWindows((h, param) => {
      uint owner; RECT r;
      GetWindowThreadProcessId(h, out owner);
      if (owner != (uint)pid || !IsWindowVisible(h) || !GetWindowRect(h, out r) || r.R - r.L < 400) return true;
      found = h; return false;
    }, IntPtr.Zero);
    return found;
  }
}
'@
$p = Start-Process -FilePath $Exe -WorkingDirectory (Split-Path -Parent $Exe) -PassThru
Write-Host "Launched pid $($p.Id); waiting ${BootWait}s for boot..."
$deadline = (Get-Date).AddSeconds($BootWait)
$h = [IntPtr]::Zero
do {
    Start-Sleep -Seconds 1
    if ($p.HasExited) {
        Write-Host "FAIL: process exited during boot (code $($p.ExitCode))"
        exit 1
    }
    $found = [W2]::Find($p.Id)
    if ($found -ne [IntPtr]::Zero) { $h = $found }
} while ((Get-Date) -lt $deadline)
$r = New-Object W2+RECT; [W2]::GetWindowRect($h, [ref]$r) | Out-Null
$w = $r.R - $r.L; $hh = $r.B - $r.T
if ($h -eq [IntPtr]::Zero -or $w -lt 400) {
    Write-Host "FAIL: no main window after ${BootWait}s"
    Stop-Process -Id $p.Id -Force
    exit 1
}
$bmp = New-Object System.Drawing.Bitmap($w, $hh)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$dc = $g.GetHdc(); [W2]::PrintWindow($h, $dc, 2) | Out-Null; $g.ReleaseHdc($dc)
$png = Join-Path $out "${Tag}_boot.png"
$bmp.Save($png)
Stop-Process -Id $p.Id -Force
Write-Host "OK: window ${w}x${hh}, screenshot: $png"
exit 0
