# LogMatch for the test rigs (otp_match.ps1, bench_playnow.ps1), which poll growing
# logs every 0.5 s: each (log, pattern) keeps the byte offset its scan reached and
# reads only what was added since, instead of the whole log on every poll.
# Dot-source it: . (Join-Path $PSScriptRoot "logscan.ps1")
$logScans = @{}

# The first line of $path matching $pattern (the last one with -Last), as a regex
# Match, or $null. Case-insensitive, line by line, like Select-String. A log that
# can't be read right now (being written) counts as nothing new.
function LogMatch([string]$path, [string]$pattern, [switch]$Last) {
    $s = $logScans["$path|$pattern"]
    if (-not $s) {
        $s = @{ Pos = 0L; Hit = $null; Re = [regex]::new($pattern, "IgnoreCase") }
        $logScans["$path|$pattern"] = $s
    }
    try {
        $f = [IO.File]::Open($path, "Open", "Read", "ReadWrite, Delete")
        try {
            if ($f.Length -lt $s.Pos) { $s.Pos = 0L; $s.Hit = $null }  # a new log
            if ($s.Hit -and -not $Last) { return $s.Hit }
            $f.Position = $s.Pos
            $buf = New-Object byte[] ($f.Length - $s.Pos)
            $n = 0
            while ($n -lt $buf.Length) {
                $r = $f.Read($buf, $n, $buf.Length - $n)
                if ($r -le 0) { break }
                $n += $r
            }
        } finally { $f.Dispose() }
    } catch { return $s.Hit }
    # Whole lines only: the last one may be half written.
    $end = if ($n) { [Array]::LastIndexOf($buf, [byte]10, $n - 1) } else { -1 }
    if ($end -lt 0) { return $s.Hit }
    $s.Pos += $end + 1
    foreach ($line in ([Text.Encoding]::UTF8.GetString($buf, 0, $end) -split "\r?\n")) {
        $m = $s.Re.Match($line)
        if ($m.Success) {
            $s.Hit = $m
            if (-not $Last) { break }
        }
    }
    $s.Hit
}
