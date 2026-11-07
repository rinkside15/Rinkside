# Builds the game and launcher by hand and publishes them as the staging update, which
# only dev accounts signed in to the staging server get (tools/deploy/staging/README.md).
# Production is not touched: this is scripts\release.ps1 -NoPublish, then
# tools\deploy\publish_update.ps1 into the staging VPS's update folder.
#
#   powershell -ExecutionPolicy Bypass -File scripts\stage.ps1 -Version 0.9.0
#     -Ssh  <target>   SSH target that can write the staging update folder (default: vps,
#                      an SSH config alias)
#     -Key  <file>     SSH key ("" = the SSH config's)
# Settings: release.ps1's (NHL_DEV_TREE, NHL_BASE_PAYLOAD), plus NHL_STAGING_URL, the
# staging server's https:// address (it goes into the package as its server).
param(
    [Parameter(Mandatory = $true)][string]$Version,
    [string]$Ssh = "vps",
    [string]$Key = ""
)
$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
if ($env:NHL_STAGING_URL -notmatch '^https://') { throw "NHL_STAGING_URL must be the staging server's https:// address" }
$env:NHL_SERVER_URL = $env:NHL_STAGING_URL

& "$PSScriptRoot\release.ps1" -Version $Version -NoPublish
& "$repo\tools\deploy\publish_update.ps1" -Version $Version -Ssh $Ssh -Key $Key -Root /srv/rinkside-staging/updates
Remove-Item -Recurse -Force "$repo\out\updates" -ErrorAction SilentlyContinue  # the upload's copy
Write-Host "`nStaging $Version is published: dev accounts signed in to the staging server get it on their next start."
