# Online server deployment

One Linux VM runs everything online play needs:

| Service | Ports | What |
| --- | --- | --- |
| `nhl-blaze` | TCP 42124, 16767 | Blaze server (`tools/blazeserver`): the game's own online mode, matchmaking |
| `nhl-match` | TCP 8470, UDP 47801 | Match server (`tools/matchserver`): launcher accounts, stats, roster packs, and the game tunnel that carries players' game traffic (no router setup for anyone) |

Traffic is small (about 10 KB/s per match through the tunnel); a 1-CPU VM holds
roughly 100+ matches at once. Pick a region near the players: every packet goes
player -> server -> player.

## Build the package (Windows, from the repo root)

```
powershell -ExecutionPolicy Bypass -File tools\deploy\build_package.ps1 [-RosterPack <file.nhlpack>]
```

Makes `out\server-package\nhl-server.tar.gz`: the Blaze server for linux-arm64 and
linux-x64 (self-contained, no .NET on the VM), the match server, the roster pack
(`tools/roster_pack.py`) and `setup.sh`.

## Oracle Cloud (Always Free)

1. Sign up at cloud.oracle.com; choose a home region near the players (e.g.
   Canada Southeast (Montreal) or Canada Southeast (Toronto)).
2. **Compute > Instances > Create instance**: image **Canonical Ubuntu 24.04**,
   shape **Ampere VM.Standard.A1.Flex** (1 OCPU, 6 GB is plenty; Always Free).
   Under *Add SSH keys* paste the public key. Keep the public IPv4 address.
   ("Out of capacity": try another availability domain, or again later.)
3. **Networking > Virtual cloud networks > (the VCN) > Security Lists > Default**:
   add ingress rules from `0.0.0.0/0`: TCP 8470, TCP 42124, TCP 16767, UDP 47801.
4. Upload and install (the VM's user is `ubuntu`):

```
scp out/server-package/nhl-server.tar.gz ubuntu@<ip>:
ssh ubuntu@<ip> "tar xzf nhl-server.tar.gz && sudo nhl-server/setup.sh"
```

`setup.sh` installs into `/opt/nhl`, opens the VM's own firewall for the four
ports, and starts both services at boot. Re-run it with a new package to update
(accounts and config are kept). Players set the launcher's server to
`http://<ip>:8470`; a release names it in `server.txt` (`package_online.ps1 -Server`).

### A name and HTTPS (recommended)

Point a name at the VM (a free DuckDNS subdomain works: duckdns.org, add a
subdomain, set its IP to the VM's), open TCP 80 and 443 too, and run
`sudo nhl-server/setup.sh <name>`: Caddy then serves the match server on
`https://<name>` with a Let's Encrypt certificate it renews itself, and the
launcher's server is `https://<name>` (the game reaches the Blaze server and the
tunnel by the same name). Moving the server later only means pointing the name
at the new VM. Live: `https://nhllegacy.duckdns.org` (the server the launcher and
the game connect to); the website players visit is `https://zamboni.gg/rinkside`,
which forwards to it.

Logs: `journalctl -u nhl-blaze -f`, `journalctl -u nhl-match -f`.
Config: `/opt/nhl/blaze/zamboni-config.yml` (news text...), then
`sudo systemctl restart nhl-blaze`.

## Updating only the Discord bot

The bot (`/leaderboard`, `/stats`, `/lobbies`) is a service of its own, `nhl-bot`
(`tools/matchserver/discordbot.py`): Caddy sends `/api/discord/interactions` to it and
everything else to the match server. A bot change goes out without touching the match
server, the Blaze server or anyone's game:

```
scp tools/matchserver/discordbot.py root@<name>:/opt/nhl/match/discordbot.py
ssh root@<name> "systemctl restart nhl-bot && journalctl -u nhl-bot -n 5 --no-pager"
```

On start it registers its commands with Discord (the log says which). It reads the
match server's public API and, read-only, its database; a change that needs new data
from the match server needs a match server update too.

## Warning players before a restart

Before a deploy that restarts the servers, warn the games first: every running game
shows "The servers restart in N minutes" in its top-right corner (counting down, once
a minute), and the menus' chat says it once. Either on the admin dashboard's Overview
("Server restart warning"), or on the server:

```
sudo -u nhl python3 /opt/nhl/match/matchserver.py --db /opt/nhl/match/matchserver.db --announce-restart 15
```

`--announce-restart 0` takes it back. The match server starting again (the deploy)
clears it. With a new release published as well, the notice says both: update
RinkSide, and the servers restart in N minutes. Game builds from before the
notice had titles show a restart-only warning under "New update available", newer ones
under "Server restart".

## Updating the match server alone

`setup.sh` stops and starts both servers. When only the match server (or its website)
changed, copy `tools/matchserver/matchserver.py` and `tools/matchserver/web/` to
`/opt/nhl/match/` and `systemctl restart nhl-match`. The Blaze server keeps running,
but the game tunnel is in the match server: do it when no one is playing
(`https://<name>/api/lobbies`). Pages in `web/` alone need no restart at all.

## Releasing an update (players update automatically)

Launchers from 0.8.5 on update themselves on every start: they read
`https://<name>/updates/manifest.json`, download the files whose SHA-256 changed
(gzip), and swap them in, the launcher itself and the game program in the
install folder included (`tools/launcher/updater.h`). To ship a new version:

```
scripts\_build_vk_opt.bat                                     (the game, optimized)
powershell -File release\package_online.ps1 -Version 0.8.6 -BasePayload <0.6.0 release>\payload -Server https://nhllegacy.duckdns.org
powershell -File tools\deploy\publish_update.ps1 -Version 0.8.6
```

`publish_update.ps1` uploads the release to `/opt/nhl/updates/<version>/` and
switches `manifest.json` to it last (the previous version is kept). Files unchanged
since the live version are not uploaded but hard-linked from its folder. The
zip from `package_online.ps1` is only needed for new players.
