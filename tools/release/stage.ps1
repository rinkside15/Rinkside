# Builds the game and launcher by hand and publishes them as the staging update, which
# only dev accounts signed in to the staging server get (tools/deploy/staging/README.md).
# Production is not touched: this is tools\release\release.ps1 -NoPublish, then
# tools\deploy\publish_update.ps1 into the staging VPS's update folder.
#
#   powershell -ExecutionPolicy Bypass -File tools\release\stage.ps1 -Version 0.9.0
#     -Ssh  <target>   SSH target that can write the staging update folder (default: vps,
#                      an SSH config alias)
#     -Key  <file>     SSH key ("" = the SSH config's)
# Settings: release.ps1's (NHL_DEV_TREE, NHL_BASE_PAYLOAD); NHL_STAGING_URL overrides the
# staging server's address (it goes into the package as its server).
param(
    [Parameter(Mandatory = $true)][string]$Version,
    [string]$Ssh = "vps",
    [string]$Key = ""
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
# Put back afterwards: run from an open prompt (.\tools\release\stage.ps1), the staging address would
# otherwise stay in the session for a later release.ps1 to ship to every player.
$serverBefore = $env:NHL_SERVER_URL
$env:NHL_SERVER_URL = if ($env:NHL_STAGING_URL) { $env:NHL_STAGING_URL } else { "https://rinksidestaging.customrl.dev" }
try {
    & "$PSScriptRoot\release.ps1" -Version $Version -NoPublish
} finally {
    $env:NHL_SERVER_URL = $serverBefore
}
& "$repo\tools\deploy\publish_update.ps1" -Version $Version -Ssh $Ssh -Key $Key -Root /srv/rinkside-staging/updates
Remove-Item -Recurse -Force "$repo\out\updates" -ErrorAction SilentlyContinue  # the upload's copy
Write-Host "`nStaging $Version is published: dev accounts signed in to the staging server get it on their next start."
