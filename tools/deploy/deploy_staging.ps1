# Deploys the staging servers by hand, as .github/workflows/deploy-staging.yml does
# on pushes to staging: builds the Blaze server (linux-x64), packs it with the match
# server, and pipes the package to the staging host's deploy command
# (tools/deploy/staging/deploy.sh, which switches, restarts and rolls back).
#
#   powershell -ExecutionPolicy Bypass -File tools\deploy\deploy_staging.ps1
#     -Ssh <target>   SSH target that can run the deploy command (default: vps, an SSH
#                     config alias)
#     -PackOnly       build out\staging\staging.tar.gz and stop
#     -RustBlaze <folder>  pack this Rust Blaze build instead of building the C# one: the
#                     blazeserver-linux-x64 folder tools/deploy/build_rust_package.sh makes
#                     (documentation/servers/rust-switch.md)
# online/blazeserver needs BlazeSDK, ZamboniCommonComponents and ZProtocol next to the
# repo (online/blazeserver/README.md; the commits are in deploy-staging.yml).
param(
    [string]$Ssh = "vps",
    [switch]$PackOnly,
    [string]$RustBlaze
)
$ErrorActionPreference = "Stop"

$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$work = Join-Path $repo "out\staging"
$blaze = Join-Path $work "blaze"
$pkg = Join-Path $work "staging.tar.gz"
if (Test-Path $blaze) { Remove-Item -Recurse -Force $blaze }  # no stale files in the package

if ($RustBlaze) {
    if (-not (Test-Path (Join-Path $RustBlaze "blazeserver"))) { throw "$RustBlaze holds no blazeserver" }
    New-Item -ItemType Directory -Force $work | Out-Null
    Copy-Item -Recurse (Resolve-Path $RustBlaze).Path $blaze
} else {
    dotnet publish (Join-Path $repo "online\blazeserver\BlazeServer.csproj") -c Release -r linux-x64 `
        --self-contained true -p:PublishSingleFile=true -p:InvariantGlobalization=true -o $blaze
    if ($LASTEXITCODE -ne 0) { throw "dotnet publish failed" }
}

# Packed with Python's tarfile, not Windows tar, which drops the execute bit that
# deploy.sh checks on blaze/blazeserver. match/ is online/matchserver's files as git
# sees them (tracked and new, nothing ignored), with LF line endings as CI's checkout
# has them.
@'
import io, os, subprocess, sys, tarfile
repo, blaze, out = sys.argv[1:]
src = "online/matchserver/"
listed = subprocess.run(["git", "-C", repo, "ls-files", "-z", "--eol", "--cached", "--others", "--exclude-standard", "--", src],
                        check=True, capture_output=True).stdout.decode().split("\0")
crlf = {}  # file -> its working copy has CRLF endings (autocrlf)
for entry in filter(None, listed):
    eol, path = entry.split("\t", 1)
    if os.path.isfile(os.path.join(repo, path)):
        crlf[path[len(src):]] = "w/crlf" in eol.split()
files = sorted(crlf)
dirs = {"match"}
for f in files:
    d = os.path.dirname("match/" + f)
    while d:
        dirs.add(d)
        d = os.path.dirname(d)

def root(ti):
    ti.uid = ti.gid = 0
    ti.uname = ti.gname = "root"
    # The Rust Blaze starts rinkside-relay from beside it for relayed games.
    ti.mode = 0o755 if ti.isdir() or ti.name in ("blaze/blazeserver", "blaze/rinkside-relay") else 0o644
    return ti

with tarfile.open(out, "w:gz") as tar:
    tar.add(blaze, "blaze", filter=root)
    for d in sorted(dirs):
        tar.add(os.path.join(repo, src, d[len("match/"):]), d, recursive=False, filter=root)
    for f in files:
        path = os.path.join(repo, src, f)
        with open(path, "rb") as fh:
            data = fh.read()
        if crlf[f]:
            data = data.replace(b"\r\n", b"\n")
        ti = root(tarfile.TarInfo("match/" + f))
        ti.size, ti.mtime = len(data), int(os.path.getmtime(path))
        tar.addfile(ti, io.BytesIO(data))
'@ | python - $repo $blaze $pkg
if ($LASTEXITCODE -ne 0) { throw "packing failed" }
Write-Host "[staging] package: $pkg ($([int]((Get-Item $pkg).Length / 1MB)) MB)"
if ($PackOnly) { return }

# cmd's redirect: PowerShell 5.1 would re-encode a binary pipe to a native program.
cmd /c "ssh $Ssh /usr/local/sbin/rinkside-staging-deploy < `"$pkg`""
if ($LASTEXITCODE -ne 0) { throw "staging deploy failed (exit $LASTEXITCODE)" }
