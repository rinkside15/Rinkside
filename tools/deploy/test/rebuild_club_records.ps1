# tools/deploy/rebuild_club_records.py against a throwaway PostgreSQL (Blaze's clubs table, as the
# Rust Blaze makes it) and a matchserver.db (the match server's own eashl_games table):
#   - club 1 "Real Home" 5-4-0: two real club games (beat club 2 4-2, lost to club 2 in OT 2-3)
#     -> 1-0-1, last game an OTL against "Real Away"
#   - club 2 "Real Away" 3-3-0: the other side -> 1-1-0, last game a W
#   - club 3 "Pickup Only" 2-1-0: only Team Play results, no club game -> 0-0-0, no last game
#   - clubs 4 "Untouched" and 5 "Shootout" 0-0-0: one real club game, 5 won it 2-1 in a shootout
#     -> 4 0-0-1, 5 1-0-0 (a record missing a real game is put right too)
# Checks: the dry run changes nothing and lists all 5 clubs; --apply writes exactly the rebuilt rows;
# a second run finds nothing to change. Output in <Out>\summary.txt (PASS/FAIL per check).
#   powershell -ExecutionPolicy Bypass -File tools\deploy\test\rebuild_club_records.ps1 -Out <dir>
param(
    [Parameter(Mandatory = $true)][string]$Out,
    [string]$PgBin = "C:\Users\vezin\Downloads\pgsql-portable\pgsql\bin",
    [int]$PgPort = 55435
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..")).Path
New-Item -ItemType Directory -Force $Out | Out-Null
$Out = (Resolve-Path $Out).Path
$summary = Join-Path $Out "summary.txt"
Set-Content $summary "rebuild_club_records.ps1 at $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')"
$verdicts = @()
function Verdict([string]$what, $pass, [string]$detail = "") {
    $script:verdicts += "{0} {1}{2}" -f $(if ([bool]$pass) { "PASS" } else { "FAIL" }), $what, $(if ($detail) { ": $detail" } else { "" })
}
$pgData = Join-Path $Out "pg"
$psql = Join-Path $PgBin "psql.exe"
function Sql([string]$sql) {
    $o = & $psql -h 127.0.0.1 -p $PgPort -U postgres -d rinkside -v ON_ERROR_STOP=1 -tA -c $sql 2>&1
    if ($LASTEXITCODE) { throw "psql: $o" }
    ($o -join "`n").Trim()
}
function Rebuild([string[]]$extra) {
    # --psql is split as a POSIX shell would: forward slashes (a backslash escapes).
    $ErrorActionPreference = "Continue"
    $o = & py (Join-Path $repo "tools\deploy\rebuild_club_records.py") --match-db $matchDb --psql "$($psql.Replace('\', '/')) -h 127.0.0.1 -p $PgPort -U postgres -d rinkside" @extra 2>&1
    $text = ($o -join "`n")
    Add-Content $summary "--- rebuild $($extra -join ' ') (exit $LASTEXITCODE)`n$text"
    $text
}
$state = "SELECT string_agg(club_id || ' ' || wins || '-' || losses || '-' || otl || ' ' || last_result || ' ' || last_oppo || ' ' || last_oppo_name, '; ' ORDER BY club_id) FROM clubs"
try {
    Remove-Item -Recurse -Force $pgData -ErrorAction SilentlyContinue
    & (Join-Path $PgBin "initdb.exe") -D $pgData -U postgres -A trust -E UTF8 *> (Join-Path $Out "initdb.log")
    Start-Process -FilePath (Join-Path $PgBin "pg_ctl.exe") -WindowStyle Hidden -ArgumentList @(
        "start", "-D", "`"$pgData`"", "-o", "`"-p $PgPort`"", "-l", "`"$(Join-Path $Out 'pg.log')`"") | Out-Null
    $end = (Get-Date).AddSeconds(30)
    do { Start-Sleep -Milliseconds 500; & (Join-Path $PgBin "pg_isready.exe") -h 127.0.0.1 -p $PgPort *> $null } while ($LASTEXITCODE -and (Get-Date) -lt $end)
    & (Join-Path $PgBin "createdb.exe") -h 127.0.0.1 -p $PgPort -U postgres rinkside
    # Blaze's clubs table (tools/rinkside-rs/crates/blazeserver/src/db/mod.rs).
    Sql @"
CREATE TABLE clubs (club_id BIGSERIAL PRIMARY KEY, name TEXT NOT NULL, domain_id BIGINT NOT NULL DEFAULT 1,
  settings TEXT NOT NULL, tags TEXT NOT NULL DEFAULT '', created BIGINT NOT NULL, wins INT NOT NULL DEFAULT 0,
  losses INT NOT NULL DEFAULT 0, otl INT NOT NULL DEFAULT 0, last_game_time BIGINT NOT NULL DEFAULT 0,
  last_result TEXT NOT NULL DEFAULT '', last_oppo BIGINT NOT NULL DEFAULT 0, last_oppo_name TEXT NOT NULL DEFAULT '');
INSERT INTO clubs (club_id, name, settings, created, wins, losses, otl, last_game_time, last_result, last_oppo, last_oppo_name) VALUES
  (1, 'Real Home', '{}', 1, 5, 4, 0, 900, 'W', 3, 'Pickup Only'),
  (2, 'Real Away', '{}', 1, 3, 3, 0, 900, 'L', 3, 'Pickup Only'),
  (3, 'Pickup Only', '{}', 1, 2, 1, 0, 900, 'L', 1, 'Real Home'),
  (4, 'Untouched', '{}', 1, 0, 0, 0, 0, '', 0, ''),
  (5, 'Shootout', '{}', 1, 0, 0, 0, 0, '', 0, '');
"@ | Out-Null
    # The match server's club games (tools/matchserver/matchserver.py eashl_games).
    $matchDb = Join-Path $Out "matchserver.db"
    Remove-Item $matchDb -ErrorAction SilentlyContinue
    $seed = Join-Path $Out "seed_matchdb.py"
    Set-Content -Encoding ascii $seed @"
import sqlite3, sys
db = sqlite3.connect(sys.argv[1])
db.executescript('''CREATE TABLE eashl_games (id TEXT PRIMARY KEY, home_id INTEGER NOT NULL, home_name TEXT NOT NULL,
  home_score INTEGER NOT NULL, away_id INTEGER NOT NULL, away_name TEXT NOT NULL, away_score INTEGER NOT NULL,
  overtime INTEGER NOT NULL DEFAULT 0, created REAL NOT NULL);''')
db.executemany('INSERT INTO eashl_games VALUES (?,?,?,?,?,?,?,?,?)', [
  ('g1', 1, 'Real Home', 4, 2, 'Real Away', 2, 0, 100.5),
  ('g2', 2, 'Real Away', 3, 1, 'Real Home', 2, 1, 200.0),
  ('g3', 5, 'Shootout', 2, 4, 'Untouched', 1, 1, 150.0)])
db.commit()
"@
    & py $seed $matchDb
    if ($LASTEXITCODE) { throw "matchserver.db seed failed" }
    $before = Sql $state
    $dry = Rebuild @()
    Verdict "the dry run writes nothing" ((Sql $state) -eq $before) ""
    Verdict "the dry run lists the 5 clubs that change" ($dry -match "5 of 5 clubs change") (($dry -split "`n") | Select-Object -Last 1)
    $null = Rebuild @("--apply")
    $after = Sql $state
    $want = "1 1-0-1 OTL 2 Real Away; 2 1-1-0 W 1 Real Home; 3 0-0-0  0 ; 4 0-0-1 OTL 5 Shootout; 5 1-0-0 W 4 Untouched"
    Verdict "--apply writes the records of the real club games only" ($after -eq $want) $after
    $again = Rebuild @("--apply")
    Verdict "a second run changes nothing" ($again -match "0 of 5 clubs change") (($again -split "`n") | Select-Object -Last 1)
} catch {
    Verdict "run completed" $false "$_"
} finally {
    & (Join-Path $PgBin "pg_ctl.exe") stop -D $pgData -m fast *> $null
}
Add-Content $summary "" ; Add-Content $summary $verdicts
Write-Host ($verdicts -join "`n")
