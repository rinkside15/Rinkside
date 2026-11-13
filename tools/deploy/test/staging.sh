#!/usr/bin/env bash
# The staging blue/green layout on local Docker (compose.yml, project rinkside-staging, host
# ports 42124/16767/16768): install.sh's config part on a single-Blaze folder of before, then
# deploy.sh (as the CI runs it) three times: into slot b, into slot a while b holds a game
# (b drains), refused while b drains; b exits 0 and stays down.
# Run from Git Bash after slots.sh (it uses that run's Blaze build and client in out/slots):
# bash tools/deploy/test/staging.sh. Every check's result goes to out/staging/results.log.
set -uo pipefail
export MSYS_NO_PATHCONV=1
here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/../../.." && pwd)"
slots="$here/out/slots"
out="$here/out/staging"
srv="$out/srv"
mkdir -p "$out"
exec > >(tee "$out/results.log") 2>&1
export STAGING_DIR="$srv"
export PATH="$here/host:$PATH"   # ln -sfn as a junction
fails=0
ok() { echo "ok   $1"; }
bad() { echo "FAIL $1"; fails=$((fails + 1)); }
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }
until_() { for _ in $(seq "$1"); do eval "$2" && return 0; sleep 1; done; return 1; }
client() { (cd "$slots/client" && dotnet slotclient.dll "$@" 2>&1); }
dc() { (cd "$srv" && docker compose "$@"); }
state() { docker inspect -f '{{.State.Status}} {{.State.ExitCode}} {{.RestartCount}}' "rinkside-staging-$1-1" 2>/dev/null; }

# A staging folder as install.sh left it before slots: data/blaze with its config.
rm -rf "$srv"; mkdir -p "$srv"/data/slots/a "$srv"/data/slots/b "$srv"/data/redirector "$srv"/config "$srv"/data/blaze "$srv"/data/match "$srv"/data/pg "$srv"/releases
cp "$repo/tools/deploy/staging/compose.yml" "$srv/"
python -c 'import secrets; print("DB_PASSWORD=" + secrets.token_hex(16)); print("STAGING_DOMAIN=staging.invalid")' > "$srv/.env"
python -c 'import secrets; print(secrets.token_hex(24))' > "$srv/config/server.key"
python -c 'import secrets; print(secrets.token_hex(24))' > "$srv/config/observer.key"
. "$srv/.env"
cat > "$srv/data/blaze/zamboni-config.yml" <<EOF
CoreServerIp: auto
LogLevel: Info
ZamboniTopology: PeerHosted
StartLocalGameServerProvider: true
MatchServerUrl: http://match:8470
MatchServerKey: $(cat "$srv/config/server.key")
NewsTitle: RinkSide staging
NewsText: Staging server for builds under test.
DatabaseConnectionString: Host=db;Port=5432;Username=nhl;Password=$DB_PASSWORD;Database=rinkside
ObserverKey: $(cat "$srv/config/observer.key")
EOF
printf 'MatchmakingServers:\n- 127.0.0.1\nPublicIp: auto\nZProtocolPort: 3737\nPortRangeStart: 17600\nPortRangeEnd: 17619\n' > "$srv/data/blaze/game-server-provider-config.yml"

# install.sh's Blaze config part (the rest needs root, Caddy and a deploy user).
section="$(sed -n '/^# Blaze.s configs live/,/^# The CI deploy user/p' "$repo/tools/deploy/staging/install.sh")"
dir="$srv" bash -c "chown() { :; }; dir=\"$srv\"; DB_PASSWORD=$DB_PASSWORD; $section"
check "install: slot a from data/blaze, slot b, redirector" "grep -q '^Slot: a' $srv/data/slots/a/zamboni-config.yml && grep -q '^ObserverKey:' $srv/data/slots/b/zamboni-config.yml && grep -q '^CoreServerPort: 16768' $srv/data/slots/b/zamboni-config.yml && grep -q '^PortRangeStart: 17610' $srv/data/slots/b/game-server-provider-config.yml && grep -q '^DrainFile: /work/drain' $srv/data/slots/a/zamboni-config.yml && grep -q '^RedirectTargetFile: /slots/active' $srv/data/redirector/zamboni-config.yml && [ \"\$(cat $srv/data/slots/active)\" = 16767 ]"
dc up -d --remove-orphans db >/dev/null 2>&1

# The package, as the CI sends it.
pkg="$out/pkg"
rm -rf "$pkg"; mkdir -p "$pkg"
cp -r "$slots/pkg/nhl-server/blazeserver-linux-x64" "$pkg/blaze"
cp -r "$slots/pkg/nhl-server/matchserver" "$pkg/match"
(cd "$pkg" && tar -czf ../package.tar.gz blaze match)
# Windows files have no exec bit: -x on the Linux binary becomes -f here.
deploy() { bash <(tr -d '\r' < "$repo/tools/deploy/staging/deploy.sh" | sed 's|-x "$new/blaze/blazeserver"|-f "$new/blaze/blazeserver"|') < "$out/package.tar.gz"; }

echo "== deploy 1 (slot b)"
deploy > "$out/deploy1.log" 2>&1
check "deploy 1 exit 0" "[ \$? -eq 0 ]"
check "slot b active, redirector and tunnel up" "[ \"\$(cat $srv/data/slots/active)\" = 16768 ] && state blaze-b | grep -q '^running' && state redirector | grep -q '^running' && state tunnel | grep -q '^running'"
check "redirector answers slot b" "until_ 20 \"client redirect 127.0.0.1 42124 | grep -q ':16768\$'\""
sleep 2
echo "== deploy 2 (slot a) while slot b holds a game"
rm -f "$out/release"
(cd "$slots/client" && dotnet slotclient.dll session 127.0.0.1 16768 user_1 1001 create "hold:$(cygpath -w "$out/release")" > "$out/holder.log" 2>&1 &)
check "a game on slot b" "until_ 30 \"grep -q 'create ok' $out/holder.log\""
tunnel_id="$(docker inspect -f '{{.Id}}' rinkside-staging-tunnel-1)"
redir_id="$(docker inspect -f '{{.Id}}' rinkside-staging-redirector-1)"
deploy > "$out/deploy2.log" 2>&1
check "deploy 2 exit 0" "[ \$? -eq 0 ]"
check "slot a active, b drains its game" "[ \"\$(cat $srv/data/slots/active)\" = 16767 ] && [ -f $srv/data/slots/b/drain ] && until_ 10 \"docker logs rinkside-staging-blaze-b-1 2>&1 | grep -q 'drain: waiting for game'\""
check "tunnel and redirector not recreated" "[ \"\$(docker inspect -f '{{.Id}}' rinkside-staging-tunnel-1)\" = $tunnel_id ] && [ \"\$(docker inspect -f '{{.Id}}' rinkside-staging-redirector-1)\" = $redir_id ]"
check "redirector answers slot a" "client redirect 127.0.0.1 42124 | grep -q ':16767\$'"
check "draining slot b refuses a new game" "client session 127.0.0.1 16768 user_2 1002 create | grep -q 'create error GAMEMANAGER_ERR_GAME_PROTOCOL_VERSION_MISMATCH'"
check "slot a makes games" "client session 127.0.0.1 16767 user_3 1003 create | grep -q 'create ok'"
deploy > "$out/deploy3.log" 2>&1
check "deploy 3 refused while b drains" "[ \$? -ne 0 ] && grep -q 'refused: slot b still drains' $out/deploy3.log"
touch "$out/release"
check "slot b exits 0 once its game ends, and stays down" "until_ 30 \"state blaze-b | grep -q '^exited 0'\" && sleep 8 && state blaze-b | grep -q '^exited 0 0'"
check "releases: kept the linked ones" "[ -d \"\$(readlink $srv/slot-b)\" ] && [ -d \"\$(readlink $srv/tunnel-release)\" ]"
dc logs --no-color > "$out/compose.log" 2>&1
echo "failures: $fails"
[ -n "${KEEP:-}" ] || dc down --remove-orphans >/dev/null 2>&1
exit $fails
