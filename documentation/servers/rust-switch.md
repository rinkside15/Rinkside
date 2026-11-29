# Switching production to the Rust servers

How to move each server from the Python and C# implementations to their Rust ports
(`tools/rinkside-rs`), what carries over untouched, what was tested before the switch, and how to go
back. Nothing here has been done on a server yet: production still runs `matchserver.py`, `discordbot.py`
and `blazeserver`.

## What switches

| Server | Today (unit) | Rust | Same flags and files |
|---|---|---|---|
| Match server api | `matchserver.py --role api ...` (`nhl-match`) | `rinkside-match --role api ...` | every flag; `matchserver.db`, `gmconnected.db`; finds `web/` beside the binary (or `RINKSIDE_WEB_ROOT`), and `nhlng-roster-meta.xml` (GM Connected custom rosters) beside the binary |
| Game tunnel | `matchserver.py --role tunnel ...` (`nhl-tunnel`) | `rinkside-match --role tunnel ...` | every flag; a Rust tunnel works with a Python api and the reverse |
| Discord bot | `discordbot.py ...` (`nhl-bot`) | `rinkside-bot ...` | every flag |
| Blaze slots, redirector | `slots/<a\|b>/build/blazeserver` (`nhl-blaze@`, `nhl-redirector`) | `rinkside-blaze`, installed as `build/blazeserver` | `zamboni-config.yml`, `game-server-provider-config.yml`, `hut/` beside the binary, the PostgreSQL database, `ResultQueuePath` |
| Game servers (relays) | `ZamboniDedicated` children of Blaze's provider | `rinkside-relay` beside `rinkside-blaze` | the provider config; `--managed` JSON lines |
| Data tools | `tools/*.py` | `rinkside-data <tool>` | byte-identical output (12/12 golden); callers not switched |

## What carries over (tested both ways)

- Match server database: each implementation signs in on and reads a database the other wrote, with production
  scrypt cost (`rinkside-match-harness`, check `db.written_by_the_other_impl`). Foreign keys stay off as in Python.
- Blaze database: a database made by C# opens in Rust and the reverse (`rinkside-blaze-harness dbcompat`, 78/78);
  in the switch rig a C# slot and a Rust slot share one PostgreSQL.
- Result queue: files left by one implementation are sent by the other (`queuecompat`, 11/11).
- Config: the same keys and defaults; YAML block style, and flow lists and maps one level deep.
- Logs: the same layout and messages, `BlazeUtils` request lines included, so log searches keep working.

## Tested before the switch (2026-11-29, `rust-port`)

- Conformance, Windows: Blaze 228/228 and 397/397 with the database (C# fails one, "provider address": with a
  hand-set PublicIp it cannot reach, C# joins fail; Rust reaches its own provider on loopback); match server 144
  (Python) and 143 + 1 skip (Rust); relay 23/23; codec 682/682. Linux: Blaze 228/228 without the database, match
  server 144/144 both, relay 23/23.
- The real game on the Rust servers (`$env:RINKSIDE_SERVERS = "rust"`, optimized build): friend Versus, relay Versus,
  and three-copy Team Play through period changes, all PASS.
- A live blue/green switch with a match in progress (`otp_match.ps1 -SwitchAt 3`, shared PostgreSQL): C# slot a to
  Rust slot b (`$env:RINKSIDE_SERVERS_SLOT_B = "rust"`), 11/11 PASS; and back, Rust slot a to C# slot b, 11/11 PASS.
  The match on the draining slot ends normally, the draining slot refuses new sessions with the version popup and
  exits 0, and new sign-ins land on the other slot.
- Speed, CPU and memory: [rust-port-benchmarks.md](rust-port-benchmarks.md).
- Later (2026-11-29 evening, branch `fix/hut-csharp-20261129`): Blaze `conformance --db` 399/399 (C# 398, "provider
  address"), `dbcompat` C# <-> Rust 80/80. The packages below, built in `rust:1`: they pass `blaze_deploy.sh`'s and the
  staging `deploy.sh`'s package checks, keep `rinkside-relay` executable, and start on Debian 12 (glibc 2.36,
  `runtime-deps:8.0`), Blaze as the staging containers' uid 10001.

Not tested: real players, a production-sized database, a deploy of these packages on staging or production, an ARM
build, and the Blaze checks with the database on Linux (they need a psql the local images lack).

## How to switch, step by step

One server at a time, staging before production, each step with its way back: Blaze first (blue/green, no match
ends), then the match server, the bot, and the game tunnel last. The deploy scripts are used as they are: the Blaze
package has the C# package's layout, and the match server, bot and tunnel switch through systemd drop-ins, which
`setup.sh` (it rewrites the unit files on every run) leaves alone.

### 0. Locally

Build (`cargo build --release` in `tools/rinkside-rs`), then `$env:RINKSIDE_SERVERS = "rust"` before any rig that starts
its servers through `scripts/online_test.ps1` (`otp_match.ps1`, `three_humans.ps1`, `coop_friend_versus.ps1`). A
live switch: `$env:RINKSIDE_SERVERS_SLOT_B = "rust"`, `scripts\otp_match.ps1 -SwitchAt 3 -Database <conn>`.

### 1. Build the Linux packages

From the repo on the dev PC (Docker; the first build downloads the crates, a few minutes):

    docker run --rm -v "${PWD}:/work/repo" -w /work/repo rust:1 bash tools/deploy/build_rust_package.sh

It writes `out/rust-package/`: `nhl-server-rust.tar.gz` (a Blaze slot package: `nhl-server/blazeserver-<rid>/` with
`blazeserver` = `rinkside-blaze`, `rinkside-relay` and `hut/`), `rinkside-match.tar.gz` (`rinkside-match`,
`rinkside-bot`, `nhlng-roster-meta.xml`) and the Blaze folder itself (`nhl-server/blazeserver-linux-x64/`, for staging). Built on `rust:1` the
binaries need glibc 2.34+ (Ubuntu 22.04+, Debian 12+); below 2.39 each prints one line at start, `weak version
'GLIBC_2.39' not found`, and runs ([rust-linux.md](rust-linux.md) "glibc and the deploy build"). The server's
`uname -m` says `aarch64`: run the same in an arm64 container (`docker run --platform linux/arm64 ...`, an arm64
`rust:1`), which names the folder `blazeserver-linux-arm64`; not tried.

### 2. Staging: Blaze

    powershell -ExecutionPolicy Bypass -File scripts\deploy_staging.ps1 -RustBlaze out\rust-package\nhl-server\blazeserver-linux-x64

The usual staging deploy (`tools/deploy/staging/deploy.sh`): the Rust Blaze starts in the idle slot, and once healthy
takes new sign-ins while the other slot finishes its matches; unhealthy, it rolls back by itself. Staging keeps its
Python match server (its compose file runs `matchserver.py` in `python:3.12-slim`; switching it means changing that
service's image and command, not done). Check: `docker compose logs blaze-<slot>` has `Hockey Ultimate Team on` and
no `ERROR`; sign in, play a Versus match, an Online Team Play game (a relay), open HUT packs, save a squad. Back:
`deploy_staging.ps1` without `-RustBlaze`; a push to the staging branch (CI) also deploys C# again.

### 3. Production: Blaze

    scp out/rust-package/nhl-server-rust.tar.gz <server>:/tmp/
    ssh root@<server> "nhl-blaze-deploy /tmp/nhl-server-rust.tar.gz"

The Rust build goes into the idle slot; once its API answers and it reports to the match server, new sign-ins go to it
and the C# slot finishes its matches and exits. Watch `journalctl -u nhl-blaze@<slot> -f`. Back, at once:
`ssh root@<server> nhl-blaze-deploy --rollback` (sign-ins to the other slot and its C# build, which stops draining if
it still runs); later, deploy a C# package (`build_package.ps1`) the same way. The redirector stays C# (setup.sh
installs it from the C# package). After the switch a Blaze release is `build_rust_package.sh`'s package: deploying
`nhl-server.tar.gz` puts C# back in that slot.

### 4. Production: match server (`nhl-match`)

As root on the server; the drop-in takes the unit's own arguments, so it matches this server's flags:

    mkdir -p /opt/nhl/rust && tar -xzf /tmp/rinkside-match.tar.gz -C /opt/nhl/rust --strip-components=1 --no-same-owner
    mkdir -p /etc/systemd/system/nhl-match.service.d
    { echo '[Service]'; echo 'ExecStart='
      systemctl cat nhl-match | sed -n 's|^ExecStart=/usr/bin/python3 /opt/nhl/match/matchserver.py |ExecStart=/opt/nhl/rust/rinkside-match |p'
      echo 'Environment=RINKSIDE_WEB_ROOT=/opt/nhl/match/web'; } > /etc/systemd/system/nhl-match.service.d/rust.conf
    cat /etc/systemd/system/nhl-match.service.d/rust.conf   # one ExecStart= with every argument
    systemctl daemon-reload && systemctl restart nhl-match
    journalctl -u nhl-match -n 20 --no-pager               # "http on :8470"

The tar puts `nhlng-roster-meta.xml` beside `rinkside-match`, where it reads players' roster saves (GM Connected
custom rosters, `/api/gmc/roster`); without it an upload answers 500. Custom rosters live in `gmconnected.db`
(`gmc_custom_rosters`), which both implementations read and write alike.
Same database file, same user; restarting `nhl-match` ends no match (the tunnel is `nhl-tunnel`). Back:
`rm /etc/systemd/system/nhl-match.service.d/rust.conf && systemctl daemon-reload && systemctl restart nhl-match`.
A `setup.sh` run that changes `nhl-match`'s arguments needs the drop-in written again (the same commands).
`MALLOC_ARENA_MAX=2` comes from the unit: to drop it for Rust (decision below) add `UnsetEnvironment=MALLOC_ARENA_MAX`
to the drop-in.

### 5. Production: Discord bot (`nhl-bot`)

    mkdir -p /etc/systemd/system/nhl-bot.service.d
    { echo '[Service]'; echo 'ExecStart='
      systemctl cat nhl-bot | sed -n 's|^ExecStart=/usr/bin/python3 /opt/nhl/match/discordbot.py |ExecStart=/opt/nhl/rust/rinkside-bot |p'; } > /etc/systemd/system/nhl-bot.service.d/rust.conf
    systemctl daemon-reload && systemctl restart nhl-bot

Back: remove `nhl-bot.service.d/rust.conf`, `daemon-reload`, restart.

### 6. Production: game tunnel (`nhl-tunnel`), last

Restarting the tunnel drops the traffic of matches in progress: only when none is running. Step 4's commands with
`nhl-tunnel` for `nhl-match` (its `ExecStart` runs `matchserver.py --role tunnel`, the same prefix) and without the
`RINKSIDE_WEB_ROOT` line. A Rust tunnel works with a Python api and the reverse. Back: remove its drop-in, restart
between matches.

## Decisions before production

- Leave `setup.sh` and `blaze_deploy.sh` as they are (the steps above), or teach `setup.sh` the Rust binaries so the
  drop-ins and the second package go away (then through `tools/deploy/test/slots.sh`).
- `MALLOC_ARENA_MAX=2` in `nhl-match`: it costs `rinkside-match` about a third of its signed-in throughput, which
  sets its own allocator thresholds ([rust-linux.md](rust-linux.md)); drop it from the Rust drop-in, or keep it for memory.
- The server's architecture (`uname -m`): `tools/deploy/README.md` suggests an Oracle Ampere A1 VM, which is ARM
  (`aarch64`). Its arm64 build has not been made or tested: it needs an arm64 machine or container (or a cross
  toolchain), and then the same checks on it as the x64 packages had.
- Keep the C# package of the same release at hand, and the C# slot's build for `--rollback`, until the first real
  matches on the Rust slot look right.
