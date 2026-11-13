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

mkdir -p "$dir"/config "$dir"/data/blaze "$dir"/data/match "$dir"/data/pg "$dir"/releases "$dir"/updates
chown -R "${SUDO_USER:-root}" "$dir"/updates  # launcher updates are uploaded as the SSH user, as on production
chmod 755 "$dir"/updates
install -m 644 "$here/compose.yml" "$dir/compose.yml"
install -m 755 -o root -g root "$here/deploy.sh" /usr/local/sbin/rinkside-staging-deploy

# Secrets, made once and kept.
if [ ! -f "$dir/.env" ]; then
  printf 'DB_PASSWORD=%s\nSTAGING_DOMAIN=%s\n' "$(openssl rand -hex 16)" "$domain" > "$dir/.env"
fi
chmod 600 "$dir/.env"
[ -f "$dir/config/server.key" ] || openssl rand -hex 24 > "$dir/config/server.key"
# Spectating: Blaze's ObserverKey, which the match server shows Blaze's API for watcher lists
# and website Watch (--observer-key-file).
[ -f "$dir/config/observer.key" ] || openssl rand -hex 24 > "$dir/config/observer.key"
# shellcheck disable=SC1091
. "$dir/.env"

# Blaze's configs live in its working directory (data/blaze), as on production.
if [ ! -f "$dir/data/blaze/zamboni-config.yml" ]; then
  cat > "$dir/data/blaze/zamboni-config.yml" <<EOF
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
fi
if [ ! -f "$dir/data/blaze/game-server-provider-config.yml" ]; then
  cat > "$dir/data/blaze/game-server-provider-config.yml" <<EOF
MatchmakingServers:
- 127.0.0.1
PublicIp: auto
ZProtocolPort: 3737
PortRangeStart: 17600
PortRangeEnd: 17619
EOF
fi
# Added to configs made before spectating.
grep -q '^ObserverKey:' "$dir/data/blaze/zamboni-config.yml" ||
  echo "ObserverKey: $(cat "$dir/config/observer.key")" >> "$dir/data/blaze/zamboni-config.yml"
chown -R 10001:10001 "$dir/data/blaze" "$dir/data/match" "$dir/config/server.key" "$dir/config/observer.key"
chmod 600 "$dir/config/server.key" "$dir/config/observer.key" "$dir/data/blaze/zamboni-config.yml"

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
docker compose pull -q db blaze match
docker compose up -d db
echo "Installed. Deploys arrive through rinkside-staging-deploy (the CI); until the first one, blaze and match have no code."
