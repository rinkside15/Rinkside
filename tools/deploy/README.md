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
at the new VM. Live: `https://nhllegacy.duckdns.org` (AWS, us-east-2).

Logs: `journalctl -u nhl-blaze -f`, `journalctl -u nhl-match -f`.
Config: `/opt/nhl/blaze/zamboni-config.yml` (news text...), then
`sudo systemctl restart nhl-blaze`.
