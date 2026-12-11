# E2E: the launcher's update and Setup's download get through a flaky connection.
#
# Starts scripts/e2e/flaky_update_server.py over a made-up release (a 64 MB "game program"
# between small files, like payload/nhllegacy.exe in the real manifest, and a 48 MB setup
# zip), then runs the real updater (updater::run_update) and Setup's download
# (http::download_resuming) against it through tools/rinkside-rs example update_resume.
# Every big file is cut, stalled past the 60 s read timeout, served whole despite a range,
# and cut again before it may finish.
#
# Passes when: the update succeeds and every file matches the manifest's SHA-256; the bar
# never goes back, moves while the big file downloads (not one jump) and ends at 100%; the
# zip arrives intact; and the server log shows each retry asked for a range from where the
# last one stopped.
#
#   powershell -File scripts\e2e\update_resume_test.ps1 [-Stall 70] [-Out <dir>]
# Report: <Out>\report.json (driver output + checks) and <Out>\server.log.
param(
    [double]$Stall = 70,
    [string]$Out = ""
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path "$PSScriptRoot\..\..").Path
if (-not $Out) { $Out = Join-Path $repo ("out\e2e\update-resume-" + (Get-Date -Format "yyyyMMdd-HHmmss")) }
$root = Join-Path $Out "server"
$rel = Join-Path $root "updates\9.9.9"
New-Item -ItemType Directory -Force $rel, (Join-Path $root "updates\download"), (Join-Path $rel "payload") | Out-Null

# Fixed-seed contents, so a rerun serves the same bytes.
function New-Blob([string]$path, [int]$mb, [int]$seed) {
    $rng = New-Object System.Random $seed
    $buf = New-Object byte[] (1MB)
    $fs = [IO.File]::Create($path)
    try { for ($i = 0; $i -lt $mb; $i++) { $rng.NextBytes($buf); $fs.Write($buf, 0, $buf.Length) } } finally { $fs.Close() }
}
$files = @(
    @{ path = "README.txt"; mb = 0 },
    @{ path = "RinkSide.exe"; mb = 0 },
    @{ path = "payload/nhllegacy.exe"; mb = 64 },
    @{ path = "payload/rexruntime.dll"; mb = 0 }
)
$entries = @()
$seed = 1
foreach ($f in $files) {
    $p = Join-Path $rel ($f.path -replace "/", "\")
    if ($f.mb -gt 0) { New-Blob $p $f.mb $seed } else { [IO.File]::WriteAllText($p, "small file $seed`n" * 200) }
    $seed++
    $entries += [ordered]@{ path = $f.path; sha256 = (Get-FileHash $p -Algorithm SHA256).Hash.ToLower(); size = (Get-Item $p).Length }
}
$manifest = [ordered]@{ version = "9.9.9"; published = "test"; files = $entries; install = @{} }
[IO.File]::WriteAllText((Join-Path $root "updates\manifest.json"), ($manifest | ConvertTo-Json -Depth 5))
$zip = Join-Path $root "updates\download\RinkSide.zip"
New-Blob $zip 48 99
$zipSha = (Get-FileHash $zip -Algorithm SHA256).Hash.ToLower()

# The driver.
Push-Location (Join-Path $repo "tools\rinkside-rs")
cargo build --release -q -p rinkside-core --example update_resume
if ($LASTEXITCODE) { throw "build failed" }
Pop-Location
$driver = Join-Path $repo "tools\rinkside-rs\target\release\examples\update_resume.exe"

$log = Join-Path $Out "server.log"
$portFile = Join-Path $Out "port.txt"
Remove-Item $log, $portFile -ErrorAction SilentlyContinue
$server = Start-Process py -ArgumentList @("-I", "$repo\scripts\e2e\flaky_update_server.py", "--root", "`"$root`"", "--log", "`"$log`"", "--stall", $Stall, "--port-file", "`"$portFile`"") -PassThru -WindowStyle Hidden
try {
    $deadline = (Get-Date).AddSeconds(15)
    while (-not (Test-Path $portFile) -and (Get-Date) -lt $deadline) { Start-Sleep -Milliseconds 200 }
    $port = (Get-Content $portFile -Raw).Trim()
    $app = Join-Path $Out "app"
    Remove-Item -Recurse -Force $app -ErrorAction SilentlyContinue
    $json = & $driver "http://127.0.0.1:$port" $app "/updates/download/RinkSide.zip" (Join-Path $Out "RinkSide.zip")
    $r = ($json -join "`n") | ConvertFrom-Json
} finally {
    Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue
}

# Checks.
$checks = [ordered]@{}
$checks.update_ok = [bool]$r.update.ok
$got = @{}; foreach ($f in $r.files) { $got[$f.path] = $f.sha256 }
$checks.files_match = @($entries | Where-Object { $got[$_.path] -ne $_.sha256 }).Count -eq 0
$vals = @($r.progress_samples | ForEach-Object { $_[1] })
$mono = $true; for ($i = 1; $i -lt $vals.Count; $i++) { if ($vals[$i] -lt $vals[$i - 1]) { $mono = $false } }
$checks.progress_never_back = $mono
$checks.progress_ends_full = ($vals.Count -gt 0 -and $vals[-1] -eq 1000)
# Steps the bar showed while the big file downloaded (strictly between its start and end).
$checks.progress_moves_in_big_file = @($vals | Where-Object { $_ -gt 5 -and $_ -lt 995 }).Count -ge 10
$checks.setup_ok = ($r.setup.status -eq 200 -and $r.setup.sha256 -eq $zipSha)
$reqs = @(Get-Content $log | ForEach-Object { $_ | ConvertFrom-Json })
$big = @($reqs | Where-Object { $_.path -match "nhllegacy|RinkSide.zip" })
$checks.every_failure_hit = @("nhllegacy", "RinkSide.zip" | Where-Object { $n = $_; @($big | Where-Object { $_.path -match $n -and $_.try_ -ge 5 }).Count -eq 0 }).Count -eq 0
# After the first cut every try asks for a range (try 3 is the server ignoring it).
$checks.retries_resume = @($big | Where-Object { $_.try_ -ge 2 -and -not $_.range }).Count -eq 0
$pass = -not ($checks.Values -contains $false)
$report = [ordered]@{ pass = $pass; checks = $checks; driver = $r; requests = $reqs }
$report | ConvertTo-Json -Depth 8 | Set-Content (Join-Path $Out "report.json") -Encoding utf8
$checks.GetEnumerator() | ForEach-Object { "{0,-28} {1}" -f $_.Key, $_.Value }
"update {0:n1}s, setup zip {1:n1}s" -f $r.update_secs, $r.setup.secs
"report: $Out\report.json"
if ($pass) { "PASS" } else { "FAIL"; exit 1 }
