# Checks logscan.ps1's LogMatch against Select-String on a log that grows between polls.
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\test_logscan.ps1
$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "logscan.ps1")
$log = Join-Path ([IO.Path]::GetTempPath()) "test_logscan-$PID.log"
$fail = 0
function Expect($what, $got, $want) {
    if ("$got" -ne "$want") { Write-Host "FAIL $what`: got '$got', want '$want'"; $script:fail++ } else { Write-Host "ok   $what" }
}
function Append([string]$text) { [IO.File]::AppendAllText($log, $text) }
function Value($m) { if ($m) { $m.Groups[1].Value } else { "none" } }
function Last($path) { Value (LogMatch $path "draws/frame=(\d+)" -Last) }
function First($path) { Value (LogMatch $path "game (\d+): play started") }

try {
    Expect "missing log" (Last $log) "none"
    Append "[nhl-vk-fps] fps=60 draws/frame=12"
    Expect "half-written line" (Last $log) "none"
    Append "`r`n[nhl-vk-fps] fps=60 draws/frame=95`r`nGame 5: Play Started`r`n"
    Expect "last, CRLF lines" (Last $log) "95"
    Expect "first, any case" (First $log) "5"
    Append "game 9: play started`n[nhl-vk-fps] draws/frame=1040 $([char]0xE9)`n[nhl-vk-fps] fps=59`n"
    Expect "last after growth" (Last $log) "1040"
    Expect "first stays first" (First $log) "5"
    Expect "nothing new keeps the last" (Last $log) "1040"

    $w = [IO.File]::Open($log, "Open", "ReadWrite", "None")
    try {
        Expect "locked log keeps the last" (Last $log) "1040"
    } finally { $w.Dispose() }

    Set-Content -Encoding ascii $log "draws/frame=3"
    Expect "a new, shorter log" (Last $log) "3"
    Expect "a new log forgets the first" (First $log) "none"

    # Against Select-String on a log grown in random chunks, polled between chunks.
    $other = "$log.2"
    $rng = [Random]::new(1)
    $text = -join (1..4000 | ForEach-Object { "[t $_] " + $(if ($rng.Next(5) -eq 0) { "draws/frame=$($rng.Next(2000))" } else { "x" }) + "`r`n" })
    for ($i = 0; $i -lt $text.Length; ) {
        $k = [Math]::Min($rng.Next(1, 3000), $text.Length - $i)
        [IO.File]::AppendAllText($other, $text.Substring($i, $k)); $i += $k
        $null = LogMatch $other "draws/frame=(\d+)" -Last
        $null = LogMatch $other "\[T 2\d\d\d\] DRAWS"
    }
    $want = Select-String -Path $other -Pattern "draws/frame=(\d+)" | Select-Object -Last 1
    Expect "last matches Select-String" (Last $other) $want.Matches[0].Groups[1].Value
    $want = Select-String -Path $other -Pattern "\[T 2\d\d\d\] DRAWS" | Select-Object -First 1
    Expect "first matches Select-String" (LogMatch $other "\[T 2\d\d\d\] DRAWS").Value $want.Matches[0].Value
} finally {
    Remove-Item -ErrorAction SilentlyContinue $log, "$log.2"
}
if ($fail) { Write-Host "$fail failed"; exit 1 }
Write-Host "all passed"
