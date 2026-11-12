#!/usr/bin/env bash
# Deploys a staging server package read from stdin: a .tar.gz holding blaze/ (the
# self-contained linux-x64 Blaze server) and match/ (tools/matchserver), as
# .github/workflows/deploy-staging.yml sends it. Installed as
# /usr/local/sbin/rinkside-staging-deploy by install.sh; the CI deploy key's
# authorized_keys line forces this command, so the key can run nothing else.
set -euo pipefail
dir=/srv/rinkside-staging
cd "$dir"

tmp="$(mktemp)"
trap 'rm -f "$tmp"' EXIT
head -c 314572800 > "$tmp"   # at most 300 MB
# Only plain relative paths: no absolute names, no "..".
if tar -tzf "$tmp" | grep -qE '(^/|(^|/)\.\.(/|$))'; then echo "refused: unsafe paths"; exit 1; fi

id="$(date -u +%Y%m%d-%H%M%S)"
new="$dir/releases/$id"
mkdir -p "$new"
tar -xzf "$tmp" -C "$new" --no-same-owner
if [ -n "$(find "$new" -type l)" ]; then rm -rf "$new"; echo "refused: links"; exit 1; fi
if [ ! -x "$new/blaze/blazeserver" ] || [ ! -f "$new/match/matchserver.py" ]; then
  rm -rf "$new"; echo "refused: not a staging package"; exit 1
fi
chmod -R a+rX,go-w "$new"   # the containers run as uid 10001

switch() { ln -sfn "$1" current.tmp && mv -T current.tmp current; }
prev="$(readlink current || true)"
switch "$new"
docker compose up -d --force-recreate blaze match
# The game tunnel starts once and is never recreated here: matches through it go on.
docker compose up -d --no-recreate tunnel

# Healthy: the match server answers and Blaze is still running 10 s later.
ok=""
for _ in $(seq 30); do
  if curl -fsS -o /dev/null http://127.0.0.1:8470/api/summary; then ok=1; break; fi
  sleep 1
done
sleep 10
[ -n "$(docker compose ps -q --status running blaze)" ] || ok=""
if [ -z "$ok" ]; then
  echo "unhealthy; rolling back to ${prev:-nothing}"
  docker compose logs --tail 30 blaze match || true
  if [ -n "$prev" ]; then switch "$prev"; docker compose up -d --force-recreate blaze match; fi
  exit 1
fi

# Keep the three newest releases (a rollback target among them).
ls -1dt releases/*/ | tail -n +4 | xargs -r rm -rf
echo "deployed $id"
