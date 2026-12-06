# STATUS: master (rust-port merged, PR #251)

Updated 2026-11-29. Master 144d7aa1 = #246 + the 2026-11-23 review's fix pass (`custom-debug`) + the Rust ports of the servers and tools + test tooling (PR #251) + PRs #247-#250. Branch `fix/hut-csharp-20261129`: the C# HUT and clubs fixes and the Rust HUT squad speed-up below. Docs map: `documentation/README.md`. Netcode plan and research: `docs/netcode-plan.md`, `docs/netcode-research/`.

## Merged in PR #251 (verified 2026-11-29)
- **Fix pass** (2026-11-23 review; its ledger is outside the repo): bounds on the 2-player input copies and lobby messages, the tunnel client, Blaze (report SQL, roles, result trust), HUT (sign-in, trades, credits), GM Connected membership, match server, relay, launcher, deploy scripts. Merged with master's HUT rules (no contracts, training boosts, Game Awards coins, favourite-team kits), both sides kept; a training boost is saved only after its card is used up.
- **Rust ports** (`tools/rinkside-rs`; off by default, nothing deployed): match server and bot, Zamboni relay, data tools, Blaze (all but the SSL redirector). Same flags, config files, databases and log lines; black-box harnesses hold both implementations to the same checks.
  - Windows: Blaze conformance 228/228, `--db` 397/397 (C# 227 and 396: it fails "provider address"), dbcompat 78/78, queuecompat 11/11, codec 682/682; match server 144 Python, 143 + 1 skip Rust; relay 23/23 both; data tools 12/12 byte-identical. Linux (Docker): Blaze 228/228, match server 144/144 both, relay 23/23. `cargo test --workspace` passes on Windows and on Linux (as `ci-linux.yml`).
  - The real game on the Rust servers (`$env:RINKSIDE_SERVERS = "rust"`): friend Versus, relay Versus, three-copy Team Play: PASS. A live blue/green switch with a match in progress, C# slot -> Rust slot and back: 11/11 each. Runbook: `documentation/servers/rust-switch.md`.
  - Speed, CPU, memory: `documentation/servers/rust-port-benchmarks.md`. Branch above (2026-11-29): C# `Clubs.Get` and hut-config.yml fixed; Rust Blaze statements prepared once per connection, 16 + 24 PostgreSQL connections, HUT's round trips and WAL flushes cut (squadLoad, squadSave, getDeckInfo, a pack's cards in one statement): every HUT step ahead of C# at 50 and 200 bench clients, p99 included (HUT phase at 200: 7.2 s C#, 1.1 s Rust). Blaze `--db` conformance 399/399 Rust, 398/399 C# ("provider address"); dbcompat 80/80; Linux build and tests pass.
- **Game**: the optimized build configures without the private tdb-rx2-ffi lib (only `release.ps1` requires it). Relay Versus (menu walk now gated), friend Versus and Team Play through period changes PASS on the Python/C# servers and on the Rust ones. C# tool tests 21/21, Python 162 + 13.
- **Test tooling**: every script that starts the game sets `NHL_MUTE=1` (measured: every copy's audio peak 0); `NHL_HEADLESS=1` cloaks the windows (no taskbar button, no focus; still drawn); `RINKSIDE_SERVERS` and `RINKSIDE_SERVERS_SLOT_B` pick the server implementations; the Blaze harness keeps its relays on loopback (no firewall prompts) and runs its checks on Linux too.

## Earlier work (in master)
- Phase 0 and waves 2-3 (server work, probes, determinism switches, orchestrator), build speed (`docs/build-speed.md`), CPU work (`docs/perf-cpu-notes.md`), spectating and live join (`docs/spectating-live-join.md`), staging (`tools/deploy/staging/README.md`), blue/green Blaze slots (`tools/deploy/README.md`).
- Phase 1 decision (user, 2026-11-04): keep client-side prediction and make the sim fast enough (E1: 9.5 ms a tick; prediction needs 3.4-6.0 ms).

## Untested
- Real players, production, other PCs, CPU classes and Proton; the Rust servers on staging (production runs them since 2026-12-02); the Blaze `--db` checks on Linux; master's HUT rules in a real game's post-game screens.
- Spectating: the final horn and post-game on a spectator, shootouts, a player pausing mid-period, Versus/HUT spectating, catch-up on a PC not running three copies.

## Known bugs
- Versus on the relay after a 4 s outage: the send clock bursts (fix G1+G2 not built); Versus/HUT sends every 34 ms against the relay's 33.3 ms tick (~2 % of ticks miss an input); a Versus two-copy join sometimes ends in "This game session is no longer available".
- C#, not fixed (recorded in `documentation/servers/blaze-rust-port.md`): with a hand-set PublicIp the machine cannot reach, every join fails; `HutCoach.Boosts` keeps every club that ever loaded its deck; the two pre-sign-in crash holes (left by choice). Fixed 2026-11-29: HUT on a new database (PR #247), hut-config.yml's last `Values` line break, `Clubs.Get` of a missing club.
- Flaky under the match harness's parallel run (each passed 3/3 alone): `records.history_h2h_last_ranked` (Python, one point off), `uploads.limited_per_account` (Rust, os error 10053).
- Fast boot never resets the clock for a profile still at the first-run prompts; `digest_compare.py` misses rows only one copy has; `hold_rate.py` cannot see stalls under 1 s; the build view builds whichever checkout it points at.
- The committed manifest holds a developer's local path.

## Before deploying
- Fix pass: GM Connected persona migration for renamed players (`documentation/servers/matchserver.md`); the runner's `.env` needs `NHL_SERVER_URL` and `NHL_PROD_SSH`; review what the next `setup.sh` run changes (`documentation/workflows/deploy-and-operations.md`); releases need `RX2FFI_LIB`.
- Rust: production runs the Rust servers since 2026-12-02 (Blaze slot b, match server, bot, tunnel; built from master 3113bbd; `documentation/servers/rust-switch.md` "Production switch, 2026-12-02"). Staging still runs Python and C#. A Blaze update is now `tools/deploy/build_rust_package.sh`'s package, copied to `/opt/nhl/rust` and deployed with `nhl-rust on blaze` (`nhl-blaze-deploy` of `nhl-server.tar.gz` puts C# back in that slot); after a `setup.sh` run that changed `nhl-match`'s, `nhl-bot`'s or `nhl-tunnel`'s arguments, `nhl-rust on <service>` again. Back: `nhl-rust off blaze|match|bot`, `nhl-rust off tunnel --now`.
- Every match server change needs the same change in `matchserver.py` and in `tools/rinkside-rs/crates/matchserver`, with a harness check where it can have one: production runs the Rust one, staging and rollback the Python one.

## Next
1. Review and merge `fix/hut-csharp-20261129`; deploy the fix pass the usual way.
2. Switch staging to the Rust servers too (production switched 2026-12-02; `documentation/servers/rust-switch.md`).
3. The perf roadmap and the sim arena (paused: `exp/perf`, `exp/perf-codegen`).

## Commands
- C#: dependencies beside the repo (CI pins them); `dotnet build tools/blazeserver/BlazeServer.csproj -c Debug`; `powershell -File tools/test_<name>.ps1`.
- Python: `python -m unittest discover -s tools/matchserver`; in `tools/`: `python -m unittest test_bench_pair test_rig_report test_spectate_texts test_digest_compare test_probe_ticks`.
- Rust (`tools/rinkside-rs`): `cargo test --workspace`; `rinkside-blaze-harness conformance [--db] --blaze <exe>`, `rinkside-match-harness conformance --impl python|rust`, `rinkside-relay-harness conformance --slow --exe <relay>`, `datatools-golden --runs 3 --generated <repo>\generated\default`.
- Game: `BOOTSTRAP.md`; `scripts\build\_build_vk_opt.bat configure`, then build (`amd_fidelityfx_vk.dll` beside the exe); rigs `scripts\e2e\otp_match.ps1 [-Versus] [-SwitchAt 3 -Database <conn>]`, `scripts\e2e\three_humans.ps1`, `scripts\e2e\coop_friend_versus.ps1 -OneVsOne`; `$env:NHL_HEADLESS = "1"`, `$env:RINKSIDE_SERVERS = "rust"`.
