# Switching production to the Rust servers

How to move each server from the Python and C# implementations to their Rust ports
(`tools/rinkside-rs`), what carries over untouched, what was tested before the switch, and how to go
back. Nothing here has been done on a server yet: production still runs `matchserver.py`, `discordbot.py`
and `blazeserver`.

## What switches

| Server | Today (unit) | Rust | Same flags and files |
|---|---|---|---|
| Match server api | `matchserver.py --role api ...` (`nhl-match`) | `rinkside-match --role api ...` | every flag; `matchserver.db`, `gmconnected.db`; finds `web/` beside the binary (or `RINKSIDE_WEB_ROOT`) |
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

Not tested: real players, a production-sized database, the deploy scripts installing Rust binaries (below),
and the Blaze checks with the database on Linux (they need a psql the local images lack).

## Order and rollback

1. **Build for Linux** on the oldest system deployed to (glibc 2.34+: Ubuntu 22.04, Debian 12; see
   [rust-linux.md](rust-linux.md) "glibc and the deploy build").
2. **Staging first**, the same steps.
3. **Blaze, through blue/green.** A server package whose `blazeserver-<rid>/blazeserver` is `rinkside-blaze`, with
   `rinkside-relay` and `hut/` beside it, goes into the idle slot as any release does (`nhl-blaze-deploy`): the old
   slot drains its matches and exits, new sign-ins go to the Rust slot. Back: deploy the C# package into the other
   slot the same way (tested in both directions above). The redirector can stay C# meanwhile.
4. **Match server.** Stop `nhl-match`, point its `ExecStart` at `rinkside-match` with the same arguments, start it;
   the database is the same file. The tunnel (`nhl-tunnel`) is restarted only between matches, so switch it
   separately and later. Back: point `ExecStart` at `matchserver.py` again.
5. **Bot**: `nhl-bot` to `rinkside-bot`, same arguments.

## Decisions before production

- `tools/deploy/setup.sh` and `blaze_deploy.sh` know only the C# package and `matchserver.py`: building a Rust server
  package (or teaching the scripts the Rust binaries) is still to do, and should go through `tools/deploy/test/slots.sh`.
- `MALLOC_ARENA_MAX=2` in `nhl-match`: it costs `rinkside-match` about a third of its signed-in throughput, which
  sets its own allocator thresholds ([rust-linux.md](rust-linux.md)); drop it from the Rust unit, or keep it for memory.
- Watch the first real matches on the Rust slot before draining the C# one for good.
