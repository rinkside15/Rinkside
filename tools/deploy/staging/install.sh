#!/usr/bin/env bash
# One-time, re-runnable setup of the staging servers on a VPS that already has Docker
# and a system Caddy with one file per site in /etc/caddy (README.md). As root, from
# a copy of this folder:   ./install.sh <staging domain> <deploy key .pub file>
# It never edits other sites: it adds /etc/caddy/rinkside-staging.caddy and one import
# line, and keeps a backup of the Caddyfile it changes.
set -euo pipefail
[ "$(id -u)" -eq 0 ] || { echo "run as root"; exit 1; }
domain="${1:?staging domain}"
pubkey="${2:?deploy public key file}"
here="$(cd "$(dirname "$0")" && pwd)"
dir=/srv/rinkside-staging

mkdir -p "$dir"/config "$dir"/data/slots/a "$dir"/data/slots/b "$dir"/data/redirector "$dir"/data/match "$dir"/data/pg "$dir"/releases "$dir"/updates
chown -R "${SUDO_USER:-root}" "$dir"/updates  # launcher updates are uploaded as the SSH user, as on production
chmod 755 "$dir"/updates
install -m 644 "$here/compose.yml" "$dir/compose.yml"
install -m 755 -o root -g root "$here/deploy.sh" /usr/local/sbin/rinkside-staging-deploy

# Secrets, made once and kept; unreadable to others from the start (umask 077), not only by the
# chmod further down, which a failed step would skip.
if [ ! -f "$dir/.env" ]; then
  (umask 077; printf 'DB_PASSWORD=%s\nSTAGING_DOMAIN=%s\n' "$(openssl rand -hex 16)" "$domain" > "$dir/.env")
fi
chmod 600 "$dir/.env"
[ -f "$dir/config/server.key" ] || (umask 077; openssl rand -hex 24 > "$dir/config/server.key")
# Spectating: Blaze's ObserverKey, which the match server shows Blaze's API for watcher lists
# and website Watch (--observer-key-file).
[ -f "$dir/config/observer.key" ] || (umask 077; openssl rand -hex 24 > "$dir/config/observer.key")
# shellcheck disable=SC1091
. "$dir/.env"

# Blaze's configs live in each slot's working directory (data/slots/<slot>), as on production.
# Slot a takes the single Blaze's of before (data/blaze, left in place).
sa="$dir/data/slots/a"
if [ ! -f "$sa/zamboni-config.yml" ] && [ -f "$dir/data/blaze/zamboni-config.yml" ]; then
  for f in "$dir"/data/blaze/*.yml; do cp -p "$f" "$sa/"; done
  if [ -d "$dir/data/blaze/result-queue" ]; then mv "$dir/data/blaze/result-queue" "$sa/"; fi
fi
if [ ! -f "$sa/zamboni-config.yml" ]; then
  (umask 077; cat > "$sa/zamboni-config.yml" <<EOF
CoreServerIp: auto
LogLevel: Info
ZamboniTopology: PeerHosted
StartLocalGameServerProvider: true
MatchServerUrl: http://match:8470
MatchServerKey: $(cat "$dir/config/server.key")
NewsTitle: RinkSide staging
RequireVerifiedPlayers: true
NewsText: Staging server for builds under test.
DatabaseConnectionString: Host=db;Port=5432;Username=nhl;Password=$DB_PASSWORD;Database=rinkside
EOF
  )
fi
if [ ! -f "$sa/game-server-provider-config.yml" ]; then
  cat > "$sa/game-server-provider-config.yml" <<EOF
MatchmakingServers:
- 127.0.0.1
PublicIp: auto
ZProtocolPort: 3737
PortRangeStart: 17600
PortRangeEnd: 17619
EOF
fi
# Added to configs made before spectating.
grep -q '^ObserverKey:' "$sa/zamboni-config.yml" ||
  echo "ObserverKey: $(cat "$dir/config/observer.key")" >> "$sa/zamboni-config.yml"
# The slots' own settings (online/blazeserver/Slots.cs), set again on every run; slot b starts from
# a copy of slot a's files. Paths are the containers' (compose.yml).
setkey() {  # <file> <key> <value>
  if grep -q "^$2:" "$1"; then sed -i "s|^$2:.*|$2: $3|" "$1"; else echo "$2: $3" >> "$1"; fi
}
slot_config() {  # <slot> <core port> <API port> <relay callback port> <provider port> <relay ports from> <to>
  local d="$dir/data/slots/$1"
  [ -f "$d/zamboni-config.yml" ] || cp -p "$sa"/*.yml "$d/"
  local c="$d/zamboni-config.yml" g="$d/game-server-provider-config.yml"
  setkey "$c" Slot "$1"
  setkey "$c" CoreServerPort "$2"
  setkey "$c" ApiServerPort "'$3'"
  setkey "$c" CoreServerZProtocolPort "$4"
  setkey "$c" HostRedirectorInstance false
  setkey "$c" DrainFile /work/drain
  if grep -q '^GameServerProviders:' "$c"; then
    sed -i "s/^    ZProtocolPort:.*/    ZProtocolPort: $5/" "$c"
  else
    printf 'GameServerProviders:\n  this:\n    Ip: auto\n    PingSitePort: 17502\n    ZProtocolPort: %s\n' "$5" >> "$c"
  fi
  setkey "$g" ZProtocolPort "$5"
  setkey "$g" PortRangeStart "$6"
  setkey "$g" PortRangeEnd "$7"
}
slot_config a 16767 8082 3939 3737 17600 17610
slot_config b 16768 8083 3941 3738 17610 17620
if [ ! -f "$dir/data/redirector/zamboni-config.yml" ]; then
  printf 'CoreServerIp: auto\nLogLevel: Info\nRedirectorOnly: true\nRedirectTargetFile: /slots/active\n' > "$dir/data/redirector/zamboni-config.yml"
fi
[ -f "$dir/data/slots/active" ] || echo 16767 > "$dir/data/slots/active"
chmod 644 "$dir/data/slots/active"
chown -R 10001:10001 "$dir/data/slots" "$dir/data/redirector" "$dir/data/match" "$dir/config/server.key" "$dir/config/observer.key"
chmod 600 "$dir/config/server.key" "$dir/config/observer.key" "$dir/data/slots/a/zamboni-config.yml" "$dir/data/slots/b/zamboni-config.yml"

# The CI deploy user: its key can only run the deploy command.
id rinkside-deploy >/dev/null 2>&1 || useradd --create-home --shell /bin/sh rinkside-deploy
install -d -m 700 -o rinkside-deploy -g rinkside-deploy /home/rinkside-deploy/.ssh
printf 'command="sudo /usr/local/sbin/rinkside-staging-deploy",restrict %s\n' "$(cat "$pubkey")" \
  > /home/rinkside-deploy/.ssh/authorized_keys
chown rinkside-deploy:rinkside-deploy /home/rinkside-deploy/.ssh/authorized_keys
chmod 600 /home/rinkside-deploy/.ssh/authorized_keys
echo 'rinkside-deploy ALL=(root) NOPASSWD: /usr/local/sbin/rinkside-staging-deploy' > /etc/sudoers.d/rinkside-staging-deploy
chmod 440 /etc/sudoers.d/rinkside-staging-deploy
visudo -cf /etc/sudoers.d/rinkside-staging-deploy >/dev/null

# Caddy: HTTPS for the match server, and launcher updates from $dir/updates for signed-in
# dev accounts only: forward_auth passes the request's Authorization header to the match
# server's /api/auth/dev and serves the file only on its 2xx (401/403 go back as they are).
cat > /etc/caddy/rinkside-staging.caddy <<EOF
$domain {
	header {
		Strict-Transport-Security "max-age=31536000"
		X-Content-Type-Options nosniff
		X-Frame-Options DENY
	}
	handle /updates/* {
		forward_auth 127.0.0.1:8470 {
			uri /api/auth/dev
			# Every route to the match server sets the client's connection (a client-sent one is replaced).
			header_up X-RinkSide-Conn {http.request.remote}
		}
		root * $dir
		file_server {
			precompressed gzip
		}
	}
	handle {
		# As production (tools/deploy/setup.sh): compressed pages and JSON, and the client's
		# connection for GM Connected.
		encode zstd gzip {
			match {
				header Content-Type text/html*
				header Content-Type text/css*
				header Content-Type text/javascript*
				header Content-Type application/json*
				header Content-Type image/svg+xml*
			}
		}
		reverse_proxy 127.0.0.1:8470 {
			header_up X-RinkSide-Conn {http.request.remote}
		}
	}
}
EOF
backup=""
if ! grep -q '^import /etc/caddy/rinkside-staging.caddy' /etc/caddy/Caddyfile; then
  backup="/etc/caddy/Caddyfile.bak-rinkside-staging-$(date +%Y%m%d%H%M%S)"
  cp /etc/caddy/Caddyfile "$backup"
  printf '\nimport /etc/caddy/rinkside-staging.caddy\n' >> /etc/caddy/Caddyfile
fi
# A config Caddy rejects is put back before anything reloads it.
if ! caddy validate --config /etc/caddy/Caddyfile --adapter caddyfile >/dev/null 2>&1; then
  [ -n "$backup" ] && cp "$backup" /etc/caddy/Caddyfile
  rm -f /etc/caddy/rinkside-staging.caddy
  echo "caddy validate failed; Caddyfile restored"; exit 1
fi
systemctl reload caddy

cd "$dir"
docker compose pull -q db blaze-a match tunnel
# The single blaze service of before is gone from compose.yml (--remove-orphans stops it):
# slot a, the redirector and the game tunnel run the deployed release until the next deploy.
if [ -e current ]; then
  for l in slot-a redirector-release tunnel-release; do [ -e "$l" ] || ln -sfn "$(readlink current)" "$l"; done
  docker compose up -d --remove-orphans db blaze-a redirector match
  docker compose up -d --no-recreate tunnel
  echo "Installed; Blaze runs in slot a. Deploys arrive through rinkside-staging-deploy (the CI)."
else
  docker compose up -d --remove-orphans db
  echo "Installed. Deploys arrive through rinkside-staging-deploy (the CI); until the first one, Blaze, match and tunnel have no code."
fi
