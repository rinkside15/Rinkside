#!/usr/bin/env bash
# Installs / updates the NHL Legacy online server on a Linux VM (Ubuntu 22.04+,
# x64 or ARM), from the package tools/deploy/build_package.ps1 makes. Run as root
# from the unpacked package:   sudo ./setup.sh [domain]
#
# With a domain (e.g. nhllegacy.duckdns.org, pointing at this machine; ports 80
# and 443 open), Caddy serves the match server over HTTPS on it with a Let's
# Encrypt certificate it renews itself; launchers then use https://<domain>.
# It also serves launcher updates from /opt/nhl/updates (published by
# tools/deploy/publish_update.ps1) at https://<domain>/updates/.
#
# Installs into /opt/nhl:
#   blaze/   the Blaze server (tools/blazeserver, self-contained build): the game's
#            own online mode; TCP 42124 (redirector) and 16767, and the Online
#            Team Play game servers it starts on UDP 17600-17700
#   match/   the match server (tools/matchserver): launcher accounts, stats,
#            roster packs on TCP 8470, the game tunnel on UDP 47801
# as the systemd services nhl-blaze and nhl-match (restart on failure, start at
# boot), run by the system user "nhl". Re-running updates the programs and keeps
# the data (accounts database, config, shared key).
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
domain="${1:-}"
[ "$(id -u)" -eq 0 ] || { echo "run as root (sudo ./setup.sh)"; exit 1; }

case "$(uname -m)" in
  aarch64|arm64) rid=linux-arm64 ;;
  x86_64|amd64)  rid=linux-x64 ;;
  *) echo "unsupported CPU: $(uname -m)"; exit 1 ;;
esac
command -v python3 >/dev/null || { apt-get update && apt-get install -y python3; }
# Pillow draws the picture a shared profile link previews with (the site works without it).
python3 -c "import PIL" 2>/dev/null || { apt-get update -qq && apt-get install -y python3-pil; }

id nhl >/dev/null 2>&1 || useradd --system --home-dir /opt/nhl --shell /usr/sbin/nologin nhl
mkdir -p /opt/nhl/blaze /opt/nhl/match
systemctl stop nhl-blaze nhl-match 2>/dev/null || true

cp -r "$here/blazeserver-$rid/." /opt/nhl/blaze/
chmod +x /opt/nhl/blaze/blazeserver
cp -r "$here/matchserver/." /opt/nhl/match/
# Only a first install takes the package's roster pack: tools/deploy/publish_rosters.ps1
# keeps the live one current, and a server update must not roll it back.
[ -f "$here/latest.nhlpack" ] && [ ! -f /opt/nhl/match/latest.nhlpack ] && cp "$here/latest.nhlpack" /opt/nhl/match/latest.nhlpack

# The key the Blaze server reports finished games to the match server with.
[ -f /opt/nhl/server.key ] || python3 -c "import secrets; print(secrets.token_hex(24))" > /opt/nhl/server.key
key="$(cat /opt/nhl/server.key)"
if [ ! -f /opt/nhl/blaze/zamboni-config.yml ]; then
  cat > /opt/nhl/blaze/zamboni-config.yml <<EOF
CoreServerIp: auto
LogLevel: Info
ZamboniTopology: PeerHosted
StartLocalGameServerProvider: true
MatchServerUrl: http://127.0.0.1:8470
MatchServerKey: $key
NewsTitle: RinkSide
RequireVerifiedPlayers: true
NewsText: Welcome! Ranked Quick Match pairs you with players who have the same rosters.
EOF
fi
# Online Team Play runs on dedicated game servers this machine starts per game
# (tools/zamboni); older configs had them off.
sed -i 's/^StartLocalGameServerProvider: false$/StartLocalGameServerProvider: true/' /opt/nhl/blaze/zamboni-config.yml
if [ ! -f /opt/nhl/blaze/game-server-provider-config.yml ]; then
  cat > /opt/nhl/blaze/game-server-provider-config.yml <<EOF
MatchmakingServers:
- 127.0.0.1
PublicIp: auto
ZProtocolPort: 3737
PortRangeStart: 17600
PortRangeEnd: 17700
EOF
fi
# Players reach the Online Team Play game servers at this machine's public address
# ("auto": the provider looks it up); older configs said 127.0.0.1.
sed -i 's/^PublicIp: 127\.0\.0\.1$/PublicIp: auto/' /opt/nhl/blaze/game-server-provider-config.yml

# Small VMs (1 GB, the free tiers) need swap for PostgreSQL and the game servers.
if [ -z "$(swapon --show)" ] && [ ! -f /swapfile ]; then
  fallocate -l 1G /swapfile && chmod 600 /swapfile && mkswap /swapfile >/dev/null && swapon /swapfile &&
    echo '/swapfile none swap sw 0 0' >> /etc/fstab
fi

# Hockey Ultimate Team keeps its clubs in PostgreSQL (database rinkside, user nhl).
command -v psql >/dev/null || { apt-get update -qq && apt-get install -y postgresql; }
systemctl enable --now postgresql >/dev/null 2>&1 || true
[ -f /opt/nhl/db.key ] || python3 -c "import secrets; print(secrets.token_hex(16))" > /opt/nhl/db.key
dbkey="$(cat /opt/nhl/db.key)"
sudo -u postgres psql -qtAc "SELECT 1 FROM pg_roles WHERE rolname='nhl'" | grep -q 1 ||
  sudo -u postgres psql -qc "CREATE ROLE nhl LOGIN PASSWORD '$dbkey'"
sudo -u postgres psql -qtAc "SELECT 1 FROM pg_database WHERE datname='rinkside'" | grep -q 1 ||
  sudo -u postgres psql -qc "CREATE DATABASE rinkside OWNER nhl"
grep -q '^DatabaseConnectionString:' /opt/nhl/blaze/zamboni-config.yml ||
  echo "DatabaseConnectionString: Host=127.0.0.1;Port=5432;Username=nhl;Password=$dbkey;Database=rinkside" >> /opt/nhl/blaze/zamboni-config.yml

chown -R nhl:nhl /opt/nhl
chmod 600 /opt/nhl/server.key /opt/nhl/db.key

cat > /etc/systemd/system/nhl-blaze.service <<EOF
[Unit]
Description=NHL Legacy Blaze server
After=network-online.target
Wants=network-online.target

[Service]
User=nhl
WorkingDirectory=/opt/nhl/blaze
ExecStart=/opt/nhl/blaze/blazeserver
Environment=DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1
StandardInput=null
Restart=always
RestartSec=3

[Install]
WantedBy=multi-user.target
EOF

# GM Connected's league service (tools/matchserver/gmconnected.py), with the league template
# the package brings (tools/gmc_template.py): off without one.
gmc=""
if [ -f /opt/nhl/match/gmc-template.json.gz ]; then gmc=" --gmc-template /opt/nhl/match/gmc-template.json.gz"; fi
# Sign in with Discord: on with a domain once the Discord application's client
# secret is in /opt/nhl/discord.secret (owner nhl, mode 600). Without that file
# the match server runs with it off. Discord sends players back to
# https://<domain>/auth/discord (set as a redirect in the Discord developer portal).
discord_client_id=1566497769882124340
discord_args=""
if [ -n "$domain" ]; then
  discord_args="--public-url https://$domain --discord-client-id $discord_client_id --discord-secret-file /opt/nhl/discord.secret"
fi
# The same application's bot token in /opt/nhl/discord-bot.token (owner nhl, mode
# 600) keeps linked players' Discord pictures current. Without it they refresh
# only when the player signs in with Discord.
discord_args="$discord_args --discord-bot-token-file /opt/nhl/discord-bot.token"
# The admin dashboard (https://<domain>/admin): the Discord ids allowed in, one a line, in
# /opt/nhl/admins.txt. The match server reads it again whenever it changes (no restart);
# an empty file lets nobody in.
[ -f /opt/nhl/admins.txt ] || echo '# Discord ids allowed into /admin, one a line' > /opt/nhl/admins.txt
discord_args="$discord_args --admins-file /opt/nhl/admins.txt"
# The staging server (tools/deploy/staging) for devs: its address, one line, in
# /opt/nhl/staging.url (owner nhl, mode 600; made with the default on first run, edit
# it to move staging). The match server hands it to dev accounts only.
[ -f /opt/nhl/staging.url ] || echo 'https://rinksidestaging.customrl.dev' > /opt/nhl/staging.url
staging=" --staging-url-file /opt/nhl/staging.url"
# Spectating (docs/spectating.md): with Blaze's ObserverKey also in /opt/nhl/observer.key
# (owner nhl, mode 600), the match server asks Blaze's API for watcher lists and Watch.
watch=""
if [ -f /opt/nhl/observer.key ]; then
  watch=" --blaze-api http://127.0.0.1:8082/nhl14 --observer-key-file /opt/nhl/observer.key"
fi
for f in /opt/nhl/discord.secret /opt/nhl/discord-bot.token /opt/nhl/admins.txt /opt/nhl/staging.url /opt/nhl/observer.key; do
  if [ -f "$f" ]; then
    chown nhl:nhl "$f"
    chmod 600 "$f"
  fi
done

# The Discord bot (/leaderboard, /stats, /lobbies, /status) runs as a service of its own, nhl-bot
# (discordbot.py), when there's a domain and a bot token: it can then be updated and
# restarted without the match server (and the game tunnel in it). The match server leaves
# the commands to it, and Caddy sends Discord's requests to it.
bot=""
bot_route=""
if [ -n "$domain" ] && [ -f /opt/nhl/discord-bot.token ]; then
  bot=1
  discord_args="$discord_args --no-discord-bot"
  bot_route="handle /api/discord/interactions {
		reverse_proxy 127.0.0.1:8475
	}
	"
fi

cat > /etc/systemd/system/nhl-match.service <<EOF
[Unit]
Description=NHL Legacy match server (accounts, stats, rosters, game tunnel)
After=network-online.target
Wants=network-online.target

[Service]
User=nhl
WorkingDirectory=/opt/nhl/match
# glibc gives each thread its own heap and seldom returns freed memory from them; two heaps kept
# tens of MB less after big GM Connected uploads (2026-11-12 measurement), at no measured speed cost.
Environment=MALLOC_ARENA_MAX=2
ExecStart=/usr/bin/python3 /opt/nhl/match/matchserver.py --db /opt/nhl/match/matchserver.db --rosters /opt/nhl/match/latest.nhlpack --server-key-file /opt/nhl/server.key --updates /opt/nhl/updates $discord_args$gmc$staging$watch
Restart=always
RestartSec=3

[Install]
WantedBy=multi-user.target
EOF

if [ -n "$bot" ]; then
cat > /etc/systemd/system/nhl-bot.service <<EOF
[Unit]
Description=NHL Legacy Discord bot (/leaderboard, /stats, /lobbies, /status)
After=network-online.target nhl-match.service
Wants=network-online.target

[Service]
User=nhl
WorkingDirectory=/opt/nhl/match
ExecStart=/usr/bin/python3 /opt/nhl/match/discordbot.py --match-server http://127.0.0.1:8470 --db /opt/nhl/match/matchserver.db --port 8475 --public-url https://$domain --discord-client-id $discord_client_id --discord-bot-token-file /opt/nhl/discord-bot.token
Restart=always
RestartSec=3

[Install]
WantedBy=multi-user.target
EOF
fi

# The VM's own firewall (Oracle's Ubuntu images reject everything but SSH).
open_port() {
  iptables -C INPUT -p "$1" --dport "$2" -j ACCEPT 2>/dev/null || iptables -I INPUT -p "$1" --dport "$2" -j ACCEPT
}
open_port tcp 8470
open_port tcp 42124
open_port tcp 16767
open_port udp 47801
open_port udp 17600:17700
# The game server provider's control port (ZProtocolPort) is for the Blaze server on
# this machine only.
iptables -C INPUT -p tcp --dport 3737 ! -i lo -j DROP 2>/dev/null || iptables -I INPUT -p tcp --dport 3737 ! -i lo -j DROP
if [ -n "$domain" ]; then
  open_port tcp 80
  open_port tcp 443
fi
if command -v netfilter-persistent >/dev/null; then netfilter-persistent save >/dev/null; fi

if [ -n "$domain" ]; then
  command -v caddy >/dev/null || { apt-get update -qq && apt-get install -y caddy; }
  mkdir -p /opt/nhl/updates
  chown -R "${SUDO_USER:-root}" /opt/nhl/updates  # publish_update.ps1 uploads (and prunes) as the SSH user
  chmod 755 /opt/nhl/updates
  cat > /etc/caddy/Caddyfile <<EOF
$domain {
	# Short links for new players: the setup program for the visitor's system (a Linux
	# browser, not Android, gets the Linux one; /download/windows and /download/linux
	# name one), and the install zip.
	@linux {
		header_regexp User-Agent (?i)linux
		not header_regexp User-Agent (?i)android
	}
	# handle (not route): handle blocks are tried before the match server's catch-all.
	handle /download {
		redir @linux /updates/download/rinkside-setup-linux 302
		redir * /updates/download/RinkSide-Setup.exe 302
	}
	redir /download/windows /updates/download/RinkSide-Setup.exe 302
	redir /download/linux /updates/download/rinkside-setup-linux 302
	redir /download.zip /updates/download/RinkSide.zip 302
	header {
		Strict-Transport-Security "max-age=31536000"
		X-Content-Type-Options nosniff
		X-Frame-Options DENY
		Referrer-Policy strict-origin-when-cross-origin
	}
	handle /updates/* {
		# The downloads are saved, not shown: the Linux setup has no extension, so no
		# type, and with nosniff a browser would show it as text.
		header /updates/download/* Content-Disposition attachment
		header /updates/download/rinkside-setup-linux Content-Type application/octet-stream
		root * /opt/nhl
		file_server {
			precompressed gzip
		}
	}
	${bot_route}handle {
		# Pages and the API's JSON go out compressed; not the rink's event stream, which is
		# sent as it happens.
		encode zstd gzip {
			match {
				header Content-Type text/html*
				header Content-Type text/css*
				header Content-Type text/javascript*
				header Content-Type application/json*
				header Content-Type image/svg+xml*
			}
		}
		reverse_proxy 127.0.0.1:8470
	}
}

# GM Connected: the game asks for its leagues over plain HTTP on port 80 of the server's
# address, with an empty Host (Xbox Live's gateway took it there): any host on port 80 that
# is not the site above.
:80 {
	handle /nhl16_hm/* {
		# The game's connection (ip:port): the game sends its ticket on a connection's first
		# request only, and the match server knows the later ones' player by it.
		reverse_proxy 127.0.0.1:8470 {
			header_up X-RinkSide-Conn {http.request.remote}
		}
	}
	handle {
		respond 404
	}
}
EOF
  systemctl enable caddy >/dev/null 2>&1 || true
  # A reload keeps open connections; a restart only when Caddy isn't running.
  systemctl reload caddy 2>/dev/null || systemctl restart caddy
fi

# The services log to the journal: at most 1 GB of it is kept (it grew past 3 GB).
journald_conf="$(printf '[Journal]\nSystemMaxUse=1G')"
if [ "$(cat /etc/systemd/journald.conf.d/rinkside.conf 2>/dev/null)" != "$journald_conf" ]; then
  mkdir -p /etc/systemd/journald.conf.d
  printf '%s\n' "$journald_conf" > /etc/systemd/journald.conf.d/rinkside.conf
  systemctl restart systemd-journald
fi

systemctl daemon-reload
systemctl enable --now nhl-match nhl-blaze
if [ -n "$bot" ]; then
  systemctl enable nhl-bot >/dev/null 2>&1
  systemctl restart nhl-bot
fi
sleep 3
systemctl --no-pager --lines=0 status nhl-match nhl-blaze || true
ip="$(curl -s https://checkip.amazonaws.com || true)"
echo
if [ -n "$domain" ]; then
  echo "Done. Launcher server address: https://$domain"
else
  echo "Done. Launcher server address: http://${ip:-<public IP of this machine>}:8470"
fi
echo "Logs: journalctl -u nhl-blaze -f   /   journalctl -u nhl-match -f   /   journalctl -u nhl-bot -f"
echo "Cloud firewall (e.g. an AWS security group): allow TCP 42124, 16767, 8470 (or 80/443),"
echo "UDP 47801 and UDP 17600-17700 (Online Team Play)."
