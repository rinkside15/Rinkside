#!/usr/bin/env bash
# Deploys a staging server package read from stdin: a .tar.gz holding blaze/ (the
# self-contained linux-x64 Blaze server) and match/ (online/matchserver), as
# .github/workflows/deploy-staging.yml sends it. Installed as
# /usr/local/sbin/rinkside-staging-deploy by install.sh; the CI deploy key's
# authorized_keys line forces this command, so the key can run nothing else.
#
# Blaze runs in two slots (blue/green, ../README.md): the package's Blaze starts in the idle
# slot, and once it is healthy new sign-ins go to it while the other slot lets its matches
# finish and exits. Refused while the idle slot still drains (two deploys in a row).
set -Eeuo pipefail   # -E: the ERR trap below also fires inside functions
dir="${STAGING_DIR:-/srv/rinkside-staging}"   # tests run it on another folder
cd "$dir"

active=a
[ "$(cat data/slots/active 2>/dev/null)" = 16768 ] && active=b
idle=b
[ "$active" = b ] && idle=a
if [ -n "$(docker compose ps -q --status running "blaze-$idle")" ]; then
  echo "refused: slot $idle still drains its last matches; deploy again once it has exited"
  echo "(docker compose logs --tail 20 blaze-$idle)"
  exit 1
fi

tmp="$(mktemp)"
trap 'rm -f "$tmp"' EXIT
head -c 314572800 > "$tmp"   # at most 300 MB
# Only plain relative paths: no absolute names, no "..". grep without -q reads to the end: -q
# quits at the first match, and tar's SIGPIPE would then fail the pipeline and skip the refusal.
if tar -tzf "$tmp" | grep -E '(^/|(^|/)\.\.(/|$))' >/dev/null; then echo "refused: unsafe paths"; exit 1; fi
# Only files and folders ("-" and "d" in the long listing), checked before anything is extracted.
if tar -tvzf "$tmp" | grep -vE '^[-d]' >/dev/null; then echo "refused: links or special files"; exit 1; fi

id="$(date -u +%Y%m%d-%H%M%S)"
new="$dir/releases/$id"
mkdir -p "$new"
tar -xzf "$tmp" -C "$new" --no-same-owner
if [ ! -x "$new/blaze/blazeserver" ] || [ ! -f "$new/match/matchserver.py" ]; then
  rm -rf "$new"; echo "refused: not a staging package"; exit 1
fi
chmod -R a+rX,go-w "$new"   # the containers run as uid 10001

link() { ln -sfn "$2" "$1.tmp" && mv -T "$1.tmp" "$1"; }   # <link> <release>
prev="$(readlink current || true)"
prev_slot="$(readlink "slot-$idle" || true)"
rollback() {
  echo "rolling back to ${prev:-nothing}, players stay on slot $active"
  docker compose logs --tail 30 "blaze-$idle" match || true
  docker compose stop "blaze-$idle" || true
  if [ -n "$prev_slot" ]; then link "slot-$idle" "$prev_slot"; fi
  if [ -n "$prev" ]; then link current "$prev"; docker compose up -d --force-recreate match || true; fi
}
# From here a failed step (docker compose up...) switches the links back before set -e exits.
trap rollback ERR
link current "$new"
link "slot-$idle" "$new"
# The redirector and the game tunnel start once, from the first release, and are never
# recreated here: sign-ins and matches through them go on.
[ -e redirector-release ] || link redirector-release "$new"
[ -e tunnel-release ] || link tunnel-release "$new"
rm -f "data/slots/$idle/drain"
docker compose up -d --force-recreate match "blaze-$idle"
docker compose up -d --no-recreate redirector tunnel

# Healthy: the match server answers, the new slot's API answers, and its presence reached the
# match server (it reports every 5 s, not draining). Asked from inside the match container.
api=8082
[ "$idle" = b ] && api=8083
health="import json, sys, urllib.request as u
u.urlopen('http://blaze-$idle:$api/nhl14/status', timeout=3)
r = u.Request('http://127.0.0.1:8470/api/server/tunnel', b'{\"op\": \"presence\"}',
              {'X-Server-Key': open('/config/server.key').read().strip()})
s = json.load(u.urlopen(r, timeout=5))['presence'].get('$idle')
sys.exit(0 if s and s['age'] < 15 and not s['draining'] else 1)"
ok=""
for _ in $(seq 60); do
  if docker compose exec -T match python3 -c "$health" 2>/dev/null; then ok=1; break; fi
  sleep 1
done
if [ -z "$ok" ]; then
  echo "unhealthy"
  trap - ERR
  rollback
  exit 1
fi
trap - ERR

# The switch: new sign-ins to the new slot; the old one drains and exits after its last match.
if [ "$idle" = a ]; then echo 16767; else echo 16768; fi > data/slots/active.tmp
chmod 644 data/slots/active.tmp
mv -f data/slots/active.tmp data/slots/active
touch "data/slots/$active/drain"

# Keep the three newest releases (a rollback target among them) and every one still linked.
keep="$(for l in current slot-a slot-b redirector-release tunnel-release; do readlink "$l" || true; done)"
for r in $(ls -1dt releases/*/ | tail -n +4); do
  printf '%s\n' "$keep" | grep -qxF "$dir/${r%/}" || rm -rf "$r"
done
echo "deployed $id: slot $idle takes new sign-ins; slot $active drains and exits after its last match"
