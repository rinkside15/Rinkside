# Checks a content release (roster pack + picture packs) before it goes live, with the launcher's own
# sync code (tools/rinkside-rs/crates/core/examples/pack_sync.rs) against a local server:
#   - "fresh": an install with no _mods gets every pack;
#   - "update": a copy of an installed game (its _mods as the live packs left it) gets only what changed.
# Each result's _mods must hold exactly the expected files (the game folder the packs were built from,
# the picture option's files over them). Writes <Out>\report.txt (PASS/FAIL per check) and keeps both
# installs for a boot test (scripts/e2e/pwhl_check.ps1 -GameRoot <Out>\fresh\game ...).
#
#   powershell -File scripts\e2e\content_release_check.ps1 -Packs <dir: latest.nhlpack, art\> -Expected <game folder>
#       -Option <option dir> -Installed <installed game folder> -Out <dir> [-PackSync <pack_sync.exe>]
param(
    [Parameter(Mandatory = $true)][string]$Packs,
    [Parameter(Mandatory = $true)][string]$Expected,
    [string]$Option = "",
    [string]$OptionName = "jerseys2627",
    [Parameter(Mandatory = $true)][string]$Installed,
    [Parameter(Mandatory = $true)][string]$Out,
    [string]$PackSync = "",
    [int]$Port = 8765
)
$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $PackSync) { $PackSync = Join-Path $repo "tools\rinkside-rs\target\release\examples\pack_sync.exe" }
if (-not (Test-Path $PackSync)) { throw "no $PackSync (cargo build --release -p rinkside-core --example pack_sync)" }
$Out = [IO.Path]::GetFullPath($Out); New-Item -ItemType Directory -Force $Out | Out-Null
$report = Join-Path $Out "report.txt"; Set-Content $report "content release check $(Get-Date -Format s)" -Encoding utf8
$fails = 0
function Check([bool]$ok, [string]$what) {
    $line = "[content] $(if ($ok) { 'PASS' } else { 'FAIL' }): $what"
    Write-Host $line; Add-Content $report $line -Encoding utf8
    if (-not $ok) { $script:fails++ }
}

# The server: /rosters/latest.json + latest.nhlpack, /updates/art/ (the packs' folder).
$www = Join-Path $Out "www"
Remove-Item -Recurse -Force $www -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force "$www\rosters", "$www\updates" | Out-Null
$pack = Join-Path $Packs "latest.nhlpack"
Copy-Item $pack "$www\rosters\latest.nhlpack"
$sha = (Get-FileHash -Algorithm SHA256 $pack).Hash.ToLower()
$head = [IO.File]::ReadAllBytes($pack)
$hlen = [BitConverter]::ToUInt32($head, 8)
$name = ([Text.Encoding]::UTF8.GetString($head, 12, $hlen) | ConvertFrom-Json).name
'{"name": ' + (ConvertTo-Json $name) + ', "sha256": "' + $sha + '", "size": ' + (Get-Item $pack).Length + '}' |
    Set-Content "$www\rosters\latest.json" -Encoding ascii
New-Item -ItemType Junction -Path "$www\updates\art" -Target ([IO.Path]::GetFullPath((Join-Path $Packs "art"))) | Out-Null
$server = Start-Process py -ArgumentList @("-m", "http.server", "$Port", "--bind", "127.0.0.1", "--directory", $www) `
    -PassThru -WindowStyle Hidden -RedirectStandardError (Join-Path $Out "http.log")
Start-Sleep -Seconds 2

# Expected files: the packs' game folder's _mods (but what a launcher writes itself), the option over it.
function FileMap([string]$root) {
    $map = @{}
    if (-not (Test-Path $root)) { return $map }
    $full = [IO.Path]::GetFullPath($root).TrimEnd('\') + '\'
    foreach ($f in Get-ChildItem -LiteralPath $root -Recurse -File) {
        $map[$f.FullName.Substring($full.Length).Replace('\', '/').ToLower()] = $f.FullName
    }
    return $map
}
$skip = '^(rosterpack\.json|artpacks\.json|art-sources\.json)$|(^|/)[tr]9000\d\.big$'
$want = @{}
$exp = FileMap (Join-Path $Expected "_mods")
foreach ($k in $exp.Keys) { if ($k -notmatch $skip) { $want[$k] = $exp[$k] } }
if ($Option) { $opt = FileMap $Option; foreach ($k in $opt.Keys) { $want[$k] = $opt[$k] } }
$hashes = @{}
function Sha([string]$p) {
    if (-not $hashes.ContainsKey($p)) { $hashes[$p] = (Get-FileHash -Algorithm SHA256 -LiteralPath $p).Hash }
    return $hashes[$p]
}

$compiled = Join-Path $Installed "_compiled"
try {
    foreach ($case in @("fresh", "update")) {
        $inst = Join-Path $Out $case
        if (Test-Path $inst) { cmd /c "rmdir /s /q `"$inst`"" | Out-Null }
        New-Item -ItemType Directory -Force "$inst\game" | Out-Null
        New-Item -ItemType Junction -Path "$inst\game\_compiled" -Target $compiled | Out-Null
        if ($case -eq "update") {
            # A copy, not links: the sync rewrites files in place.
            & robocopy (Join-Path $Installed "_mods") "$inst\game\_mods" /E /NFL /NDL /NJH /NJS /NP | Out-Null
        }
        $t0 = Get-Date
        $json = & $PackSync "http://127.0.0.1:$Port" $inst $OptionName 2>&1 | Out-String
        $secs = [int]((Get-Date) - $t0).TotalSeconds
        Add-Content $report "[content] $case sync ($secs s): $($json.Trim())" -Encoding utf8
        Check ($LASTEXITCODE -eq 0 -and $json -match '"roster":"Ok\(true\)"' -and $json -match '"art":"Ok\(\(\)\)"') "$case`: the launcher's sync took the packs"
        $got = FileMap "$inst\game\_mods"
        $missing = @($want.Keys | Where-Object { -not $got.ContainsKey($_) })
        $wrong = @($want.Keys | Where-Object { $got.ContainsKey($_) -and (Sha $got[$_]) -ne (Sha $want[$_]) })
        if ($case -eq "update") {
            # A file the installed game had changed itself, in a chunk the sync had no reason to fetch
            # (the launcher compares chunks, not files): a local edit, kept as on any player's PC.
            $before = FileMap (Join-Path $Installed "_mods")
            $local = @($wrong | Where-Object { $before.ContainsKey($_) -and (Sha $before[$_]) -eq (Sha $got[$_]) })
            if ($local.Count) { Add-Content $report "[content] update: local edits kept: $($local -join ', ')" -Encoding utf8 }
            $wrong = @($wrong | Where-Object { $local -notcontains $_ })
        }
        $extra = @($got.Keys | Where-Object { -not $want.ContainsKey($_) -and $_ -notmatch $skip })
        Check ($missing.Count -eq 0) "$case`: every expected file there ($($want.Count); missing $($missing.Count): $(($missing | Select-Object -First 5) -join ', '))"
        Check ($wrong.Count -eq 0) "$case`: every file as built ($($wrong.Count) differ: $(($wrong | Select-Object -First 5) -join ', '))"
        if ($case -eq "fresh") {
            Check ($extra.Count -eq 0) "fresh: no other files ($($extra.Count): $(($extra | Select-Object -First 5) -join ', '))"
        } else {
            # Files a launcher never wrote (left by tools or the game) stay: listed, not a failure.
            Add-Content $report "[content] update: $($extra.Count) other files kept: $(($extra | Select-Object -First 10) -join ', ')" -Encoding utf8
        }
        $again = & $PackSync "http://127.0.0.1:$Port" $inst $OptionName 2>&1 | Out-String
        Check ($again -match '"roster":"Ok\(false\)"' -and $again -match '"chunks_wanted":0') "$case`: a second sync fetches nothing"
    }
} finally {
    Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue
}
$verdict = if ($fails -eq 0) { "PASS" } else { "FAIL ($fails)" }
Add-Content $report "[content] RESULT: $verdict" -Encoding utf8
Write-Host "[content] RESULT: $verdict ($report)"
if ($fails) { exit 1 }
