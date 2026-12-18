# Builds the online server package for a Linux VM: the Blaze server as
# self-contained builds (linux-arm64 and linux-x64: the VM needs no .NET), the
# match server, the roster pack, setup.sh and blaze_deploy.sh. Upload it, unpack, sudo ./setup.sh
# (tools/deploy/README.md).
#
#   powershell -ExecutionPolicy Bypass -File tools\deploy\build_package.ps1 [-RosterPack <file.nhlpack>]
param(
    [string]$RosterPack = "out\matchserver\latest.nhlpack",
    # GM Connected's league template (python tools\content\gmc_template.py --save <Be a GM save> ...).
    [string]$GmcTemplate = "out\gmc-template.json.gz",
    [string]$OutDir = "out\server-package"
)
$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
Set-Location $repo
$stage = Join-Path $OutDir "nhl-server"
Remove-Item -Recurse -Force $stage -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $stage | Out-Null

foreach ($rid in "linux-arm64", "linux-x64") {
    dotnet publish online\blazeserver\BlazeServer.csproj -c Release -r $rid --self-contained true `
        -p:PublishSingleFile=true -p:InvariantGlobalization=true -o (Join-Path $stage "blazeserver-$rid") -v q
    if ($LASTEXITCODE) { throw "dotnet publish $rid failed" }
}
New-Item -ItemType Directory -Force (Join-Path $stage "matchserver") | Out-Null
# Every module matchserver.py imports.
Copy-Item online\matchserver\matchserver.py, online\matchserver\gmconnected.py, online\matchserver\telemetry.py,
    online\matchserver\discordbot.py, online\matchserver\spectate.py, online\matchserver\ticklogs.py,
    online\matchserver\namefilter.py, online\matchserver\tunnelsplit.py, online\matchserver\gmc_custom.py,
    online\matchserver\gmc_roster.py, online\matchserver\gmc_overall.py (Join-Path $stage "matchserver")
# GM Connected custom rosters (gmc_roster.py) build on the template tools and the roster tables' descriptions.
Copy-Item tools\content\gmc_template.py, tools\content\gmc_template32.py, tools\content\roster_xbox.py, tools\content\data\nhlng-roster-meta.xml `
    (Join-Path $stage "matchserver")
if (Test-Path $GmcTemplate) { Copy-Item $GmcTemplate (Join-Path $stage "matchserver\gmc-template.json.gz") }
else { Write-Warning "no GM Connected league template at $GmcTemplate - GM Connected will be off" }
Copy-Item -Recurse online\matchserver\web (Join-Path $stage "matchserver\web")
if (Test-Path $RosterPack) { Copy-Item $RosterPack (Join-Path $stage "latest.nhlpack") }
else { Write-Warning "no roster pack at $RosterPack - the server will offer none" }
# LF line endings: bash rejects CRLF scripts.
foreach ($script in "setup.sh", "blaze_deploy.sh") {
    $text = (Get-Content (Join-Path tools\deploy $script) -Raw) -replace "`r`n", "`n"
    [IO.File]::WriteAllText((Join-Path $stage $script), $text)
}

$tar = Join-Path $OutDir "nhl-server.tar.gz"
Remove-Item $tar -ErrorAction SilentlyContinue
tar -czf $tar -C $OutDir nhl-server
if ($LASTEXITCODE) { throw "tar failed" }
Write-Host ("Packaged {0} ({1:N1} MB)" -f $tar, ((Get-Item $tar).Length / 1MB))
