#!/usr/bin/env bash
# Updates the Blaze server without ending a match (blue/green slots, README.md). As root on
# the server; setup.sh installs it as /usr/local/sbin/nhl-blaze-deploy.
#
#   nhl-blaze-deploy <nhl-server.tar.gz>   the package build_package.ps1 makes: its Blaze build
#                                          goes into the idle slot, which starts; once healthy,
#                                          new sign-ins go to it and the other slot drains: it
#                                          lets its matches finish, starts no new one, and exits
#   nhl-blaze-deploy --rollback            new sign-ins back to the other slot and its build (the
#                                          one before), which stops draining if it still runs
#
# Refused while the idle slot still drains (two deploys in a row): wait until it has exited.
set -euo pipefail
root="${NHL_ROOT:-/opt/nhl}"   # tests run it on another folder
slots="$root/slots"
match="${NHL_MATCH_URL:-http://127.0.0.1:8470}"
[ "$(id -u)" -eq 0 ] || { echo "run as root"; exit 1; }
case "${1:-}" in
  ""|-h|--help) sed -n '2,13p' "$0"; exit 1 ;;
esac
[ -f "$slots/a/zamboni-config.yml" ] && [ -f "$slots/b/zamboni-config.yml" ] ||
  { echo "refused: no slots in $slots (run setup.sh first)"; exit 1; }
exec 9>"$slots/.deploy.lock"
flock -n 9 || { echo "refused: another deploy is running"; exit 1; }

port_of() { if [ "$1" = a ]; then echo 16767; else echo 16768; fi; }
api_of() { if [ "$1" = a ]; then echo 8082; else echo 8083; fi; }
running() { systemctl is-active --quiet "nhl-blaze@$1"; }
# A slot's drain file, in the slot's folder (the service account's): made only as a new file
# (noclobber), so never through a link put there, and left root's (Blaze only checks it exists).
drain() { rm -f "$1/drain"; (set -C; : > "$1/drain"); }
# The slot's latest presence report at the match server: "<age s> <games> <draining>", or "none".
# The key goes to curl on stdin: a command line is readable by every local user.
report() {
  printf 'X-Server-Key: %s\n' "$(cat "$root/server.key")" |
    curl -fsS -m 5 -H @- -H "Content-Type: application/json" \
      -d '{"op":"presence"}' "$match/api/server/tunnel" 2>/dev/null |
    python3 -c 'import json, sys
s = json.load(sys.stdin)["presence"].get(sys.argv[1])
print("none" if s is None else "%d %d %s" % (s["age"], len(s["games"]), str(s["draining"]).lower()))' "$1" 2>/dev/null ||
    echo none
}

old=a
[ "$(cat "$slots/active" 2>/dev/null)" = 16768 ] && old=b
new=b
[ "$old" = b ] && new=a
dir="$slots/$new"

if [ "$1" = --rollback ]; then
  [ -x "$dir/build/blazeserver" ] || { echo "refused: slot $new has no build to roll back to"; exit 1; }
  echo "rolling back: slot $new (its build is the one before) takes the players again"
else
  pkg_file="$1"
  [ -f "$pkg_file" ] || { echo "no such package: $pkg_file"; exit 1; }
  if running "$new"; then
    read -r _ games _ <<<"$(report "$new") 0 x"
    echo "refused: slot $new still drains its last matches ($games game(s) in its last report)."
    echo "Wait until it has exited (journalctl -u nhl-blaze@$new -f), or roll back with --rollback."
    exit 1
  fi
  case "$(uname -m)" in
    aarch64|arm64) rid=linux-arm64 ;;
    *) rid=linux-x64 ;;
  esac
  # As the staging deploy: a size limit, only plain relative paths, no links.
  [ "$(stat -c %s "$pkg_file")" -le 314572800 ] || { echo "refused: over 300 MB"; exit 1; }
  # grep without -q reads to the end: -q quits at the first match, and tar's SIGPIPE would then
  # fail the pipeline (pipefail) and skip the refusal.
  if tar -tzf "$pkg_file" | grep -E '(^/|(^|/)\.\.(/|$))' >/dev/null; then echo "refused: unsafe paths"; exit 1; fi
  # Only files and folders ("-" and "d" in the long listing), checked before anything is extracted.
  if tar -tvzf "$pkg_file" | grep -vE '^[-d]' >/dev/null; then echo "refused: links or special files"; exit 1; fi
  tmp="$(mktemp -d)"
  trap 'rm -rf "$tmp"' EXIT
  tar -xzf "$pkg_file" -C "$tmp" --no-same-owner
  pkg="$tmp/nhl-server"
  [ -d "$pkg" ] || pkg="$tmp"
  [ -f "$pkg/blazeserver-$rid/blazeserver" ] || { echo "refused: not a server package (no blazeserver-$rid/blazeserver)"; exit 1; }
  # Not active: it may still be restarting after a crash (systemd), which would run the build
  # while it is swapped. It takes no players.
  systemctl stop "nhl-blaze@$new" 2>/dev/null || true
  # The slot's logs stay; the build is swapped whole. build.old stays until the slot is healthy.
  rm -rf "$dir/build.new" "$dir/build.old" "$dir/build.bad"
  cp -r "$pkg/blazeserver-$rid" "$dir/build.new"
  chmod +x "$dir/build.new/blazeserver"
  if [ -d "$dir/build/logs" ]; then mv "$dir/build/logs" "$dir/build.new/logs"; fi
  if [ -d "$dir/build" ]; then mv "$dir/build" "$dir/build.old"; fi
  mv "$dir/build.new" "$dir/build"
  chown -R nhl:nhl "$dir/build"
  echo "slot $new: build installed"
fi

# Start it (or, on a rollback while it still drains, let it take games again), then wait until
# its API answers and it reported "not draining" to the match server after the drain file went.
# An older report proves nothing: one sent just before a drain began also says "not draining",
# and a slot resends an unchanged one only every 20 s.
was_running=""
if running "$new"; then was_running=1; fi
rm -f "$dir/drain"
since="$(date +%s)"
if [ -z "$was_running" ]; then
  systemctl reset-failed "nhl-blaze@$new" 2>/dev/null || true
  systemctl start "nhl-blaze@$new"
fi
ident="$(sed -n 's/^ApiServerIdentifier: *//p' "$dir/zamboni-config.yml")"
healthy=""
for _ in $(seq 90); do
  now="$(date +%s)"
  read -r age _ draining _ <<<"$(report "$new") x x x"
  # Whole seconds on both sides: 2 s of margin so the report surely came after the removal.
  if curl -fsS -m 3 -o /dev/null "http://127.0.0.1:$(api_of "$new")/${ident:-nhl14}/status" &&
     [ "$age" != none ] && [ "$age" -lt $((now - since - 2)) ] && [ "$draining" = false ] &&
     running "$new"; then
    healthy=1
    break
  fi
  sleep 1
done
if [ -z "$healthy" ]; then
  echo "slot $new is not healthy (its API, or its presence at the match server); players stay on slot $old"
  journalctl -u "nhl-blaze@$new" -n 30 --no-pager 2>/dev/null || true
  if [ -n "$was_running" ]; then
    # A rollback to a draining slot: it drains again (the other slot keeps the players).
    drain "$dir"
  else
    systemctl stop "nhl-blaze@$new"
  fi
  if [ "$1" != --rollback ]; then
    # The slot goes back to its build of before, so a --rollback never starts the failed one.
    mv "$dir/build" "$dir/build.bad"
    if [ -d "$dir/build.old" ]; then
      mv "$dir/build.old" "$dir/build"
      if [ -d "$dir/build.bad/logs" ]; then mv "$dir/build.bad/logs" "$dir/build/logs"; fi
    fi
    echo "slot $new: back on its build of before; the failed one is in $dir/build.bad"
  fi
  exit 1
fi
rm -rf "$dir/build.old"

# The switch: new sign-ins go to the new slot (the redirector reads the file every time), the
# old one drains.
echo "$(port_of "$new")" > "$slots/active.tmp"
chmod 644 "$slots/active.tmp"
mv -f "$slots/active.tmp" "$slots/active"
drain "$slots/$old"
systemctl enable --quiet "nhl-blaze@$new"
systemctl disable --quiet "nhl-blaze@$old" 2>/dev/null || true

echo "slot $new is active (core port $(port_of "$new")): new sign-ins go to it"
if running "$old"; then
  read -r _ games _ <<<"$(report "$old") 0 x"
  echo "slot $old drains: ${games} game(s) in its last report. It starts no new game and exits when the"
  echo "last one ends (at most DrainMaxMinutes, 180 by default): journalctl -u nhl-blaze@$old -f"
  echo "Its players are told to restart RinkSide after their match."
else
  echo "slot $old was not running"
fi
echo "Undo: nhl-blaze-deploy --rollback"
