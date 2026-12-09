# Per-thread CPU load of a running game, to find the thread that limits the
# frame rate (the one near 100% of a core when uncapped).
#
#   powershell -File tools\analysis\thread_cpu.ps1 [-Seconds 20] [-Top 12]
#
# Samples each thread's total CPU time twice, Seconds apart, and prints the busiest
# threads as a share of one core, with the thread's name (SetThreadDescription,
# which the SDK sets for its own threads and guest XThreads).
param([int]$Seconds = 20, [int]$Top = 12, [string]$Name = "nhllegacy")
$ErrorActionPreference = "Stop"
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class ThreadInfo {
  [DllImport("kernel32.dll", SetLastError=true)] public static extern IntPtr OpenThread(int access, bool inherit, int id);
  [DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr h);
  [DllImport("kernel32.dll", CharSet=CharSet.Unicode)] public static extern int GetThreadDescription(IntPtr h, out IntPtr desc);
  [DllImport("kernel32.dll")] public static extern IntPtr LocalFree(IntPtr p);
  public static string Name(int id) {
    IntPtr h = OpenThread(0x1000, false, id);  // THREAD_QUERY_LIMITED_INFORMATION
    if (h == IntPtr.Zero) return "";
    try {
      IntPtr p;
      if (GetThreadDescription(h, out p) < 0 || p == IntPtr.Zero) return "";
      string s = Marshal.PtrToStringUni(p); LocalFree(p); return s;
    } finally { CloseHandle(h); }
  }
}
'@
$p = Get-Process $Name | Select-Object -First 1
function Snap($proc) {
  $proc.Refresh()
  $m = @{}
  foreach ($t in $proc.Threads) {
    try { $m[$t.Id] = $t.TotalProcessorTime.TotalMilliseconds } catch {}
  }
  return $m
}
$a = Snap $p
Start-Sleep -Seconds $Seconds
$b = Snap $p
$rows = foreach ($id in $b.Keys) {
  if ($a.ContainsKey($id)) {
    [pscustomobject]@{
      Tid = $id
      Core = [math]::Round(100.0 * ($b[$id] - $a[$id]) / ($Seconds * 1000.0), 1)
      Name = [ThreadInfo]::Name($id)
    }
  }
}
$total = ($rows | Measure-Object Core -Sum).Sum
"process total: {0:N0}% of one core over {1}s ({2} threads)" -f $total, $Seconds, $rows.Count
$rows | Sort-Object Core -Descending | Select-Object -First $Top | Format-Table -AutoSize
