# The Rust servers and tools on Linux

Production runs on an Ubuntu VM, so the Rust ports (`rinkside-match` + `rinkside-bot`, `rinkside-relay`,
`rinkside-node`, `rinkside-data`) have to build and pass their harnesses there, not just on Windows. This page records
the first Linux run (2026-11-28, in Docker on the Windows dev PC), what had to change, the glibc the binaries need and
how to build them for deployment. How to run each harness in Docker: [../workflows/testing-and-rigs.md](../workflows/testing-and-rigs.md),
"The Rust harnesses on Linux (Docker)".

## Results of the first Linux run

Built in `rust:1` (Debian 13 trixie, glibc 2.41, rustc 1.99.1, Python 3.13), run in the same image unless noted.

| What | Linux | Windows |
|---|---|---|
| Build: every server and tool crate | clean, no warnings (the Blaze harness too since 2026-11-29) | clean |
| Match harness `conformance --impl python` (other impl Rust) | 144/144 | 144/144 |
| Match harness `conformance --impl rust` (other impl Python) | 144/144, 0 skipped | 143 + 1 skip |
| Relay harness `conformance --slow`, `rinkside-relay` | 21/21 | 21/21 |
| Relay harness `conformance --slow`, C# `ZamboniDedicated` (self-contained linux-x64) | 21/21 | 21/21 |
| `datatools-golden`, Python 3.12 (`python:3.12-slim`) | 12/12 byte-identical | 12/12 |
| `datatools-golden`, Python 3.13 (`rust:1`) | 11/12: art_pack's `.gz` differ in one header byte (see below) | - |
| Relay harness `conformance --slow`, `rinkside-relay`, run in `dotnet/runtime-deps:8.0` (Debian 12, glibc 2.36) | 21/21 (the node spawns relays through std's fallback, see glibc); C# relay there without `--slow`: 20/20 | - |

The Windows skip is `gmc.tunnel_never_waits_for_a_league_request` (the Rust server finished the league request before
the tunnel was asked, so there was no overlap to test); on Linux the overlap happened and the check passed.
`gmc.many_leagues` and `gmc.bodies_inflate_and_caps` run the `malloc_trim` path and pass.

## What differs between Windows and Linux in the code

| Where | Windows | Linux |
|---|---|---|
| `match-harness/src/proc.rs` | children join a kill-on-close job object | `PR_SET_PDEATHSIG` = SIGKILL in `pre_exec`. It fires when the *thread* that spawned the child exits; every check runs on its own thread that owns its servers, so that is the check's end |
| `match-harness/src/sampler.rs`, `relay-harness/src/procstat.rs`, `datatools/src/bin/golden.rs` | `GetProcessTimes`, `GetProcessMemoryInfo`, `GetSystemTimes` | `/proc/<pid>/stat` (utime+stime), `/proc/<pid>/status` (`VmRSS` as working set, `RssAnon` as private bytes, golden: `VmHWM` polled every 5 ms as the peak), `/proc/stat` (busy = all but idle and iowait) |
| `match-harness/src/machine.rs`, `relay-harness/src/machine.rs` | registry, CIM | `/proc/cpuinfo`, `/proc/meminfo`, `/etc/os-release` |
| `match-harness/src/util.rs` `PYTHON` | `python` | `python3` (Debian and Ubuntu ship no `python`) |
| `relay-harness/src/checks/node.rs` | `tasklist` / `taskkill` | `/proc/<pid>/stat` (a zombie counts as gone) / `kill(SIGKILL)` |
| `matchserver/src/gmconnected/mod.rs` `release_memory` | nothing | `malloc_trim(0)` (glibc only; `target_env = "gnu"`), runs in the GM Connected checks |
| `relay/src/tick_clock.rs` `raise_priority` | `THREAD_PRIORITY_ABOVE_NORMAL` | nothing (what the C# relay's `ThreadPriority.AboveNormal` does on Linux was not checked); the tick held 35.7 ms at worst on Linux without it |
| `node/src/relay.rs` `exit_of` | exit code | exit code or the signal that ended the relay |
| `datatools` `args::pystr`, `pyjson::text_mode`, `args::case_key`, `roster_xbox` install | `str(WindowsPath)`, CRLF text files, case-insensitive globs and Path order, profiles sorted (NTFS order) | `str(PosixPath)`, LF, case-sensitive globs and order, `read_dir` order (the same order Python's `iterdir` sees) |
| `datatools-golden` case arguments | `\` separators | `/` |
| `blaze-harness/src/blaze.rs` `Job` | the server and each node join a kill-on-close job object | each leads a process group of its own (`process_group(0)`), `kill(-pgid, SIGKILL)` when the harness drops it (the node's relays go with it), and `PR_SET_PDEATHSIG` = SIGKILL for a harness that dies |
| `blaze-harness` `bench`, `baseline`, `--db` | run | `bench`/`baseline` exit 2 with a message (the sampler and machine facts in `metrics.rs` are Windows APIs; not ported). `--db` needs the docker CLI and `docker exec psql` (`pg.rs`), which no harness image has |
| `blaze-harness` executable names | `blazeserver.exe`, `rinkside-relay.exe`, `rinkside-node.exe` | the same without `.exe` (`EXE_SUFFIX`) |

## Fixes the Linux run needed

- **Match harness:** it ran `python`, which Linux lacks (every Python check and the mixed checks failed to start).
  `uploads.limited_per_account` failed on both servers with `Broken pipe`: the server answers 413 after reading 1 MB of
  a 4 MB body and closes; Linux then fails the rest of the client's write while the 413 is already in its receive
  queue. The harness client now reads the answer after a failed write (as curl does). The servers are right; Python's
  own `test_uploads_limited_per_account` passes on Linux.
- **Relay harness:** the `node` check killed and polled relays with `taskkill`/`tasklist`, so on Linux the killed relay
  never died and the check waited forever: the node's 500 ms heartbeats kept the link's 15 s read timeout from ever
  firing. Now `kill`/`/proc`, and a frame that does not come within 15 s fails the check instead of hanging it. The
  bench's CPU and memory samples and the machine facts were empty off Windows; now from `/proc`.
- **Data tools:** 8 of 12 golden cases differed only on Linux: Windows paths in printed lines, CRLF in JSON/TSV,
  profile order and case-insensitive globs (see the table above). `datatools-golden` did not compile (no Linux
  measuring code) and passed `\`-separated paths.

## The Blaze harness on Linux (2026-11-29)

`rinkside-blaze-harness`, `rinkside-blaze`, `rinkside-relay` and `rinkside-node` built in `rust:1` and run there
(`--init`); the C# Blaze published as CI does (self-contained linux-x64 single file, invariant globalization) and run
in `rust:1` as well. Database off. Commands: [../workflows/testing-and-rigs.md](../workflows/testing-and-rigs.md).

| Command | Rust, Linux | C#, Linux | Rust, Windows (same commit) |
|---|---|---|---|
| `conformance` | 228/228 (196 s), twice | 227/228: "provider address" | 228/228 (199 s) |
| `gameservers` | 59/59, four runs | 58/59 in three runs: "provider address" | - |
| `results` | 21/21 | 21/21 | - |
| `queuecompat` Rust <-> C# | 11/11 | | - |

- **"provider address" (C# only, not Linux-specific):** with a hand-set `PublicIp` this machine cannot reach
  (192.0.2.1), C#'s provider connects to the relay's public address with no timeout
  (`GameServerProvider.SendAsync`); in Docker the connect failed after 22 s, past the check's 10 s wait for
  NotifyGameSetup. [blaze-rust-port.md](blaze-rust-port.md) records this as a C# failure already; it was not rerun
  against C# on Windows here (no Windows C# build at hand).
- **Harness port race (fixed in the harness):** one C# `gameservers` run failed "provider" with "Blaze not ready
  after 60 s": Kestrel could not bind its `ApiServerPort`, which a Blaze started in parallel had been given as its
  core port (`free_port` closes its probe socket, and Linux handed the same number out again for another address).
  `free_port` now never returns a port twice in one run. Not reproduced in the six runs after; it was intermittent,
  so the fix is unproven beyond removing the cause seen.
- **No Rust-only Linux failure:** nothing in `crates/blazeserver` changed.
- **Children:** after `gameservers` the container holds only its own shell, so the servers, nodes and relays are gone.
  Without `--init` a killed relay stays a zombie of `timeout` as PID 1 (it never reaps), which looks like a leftover.

## Python and C# on Linux (reported, not changed)

- **Python 3.13 vs 3.12, art_pack:** `gzip.compress(data, 6, mtime=0)` writes 255 ("unknown") as the gzip header's OS
  byte (byte 9) under Python 3.13, but zlib's own OS byte under 3.12 (seen here: 3 on Linux). So the art packs' `.gz`
  bytes depend on the Python version, and under 3.12 on the OS that built them; the Rust port matches 3.12 with the
  build's zlib. In each of the 11 files only that byte differs. Debian 13's default `python3` is 3.13.
- **roster_xbox install** lists profiles in file-system order (`iterdir`), so its printed lines come out in a different
  order on ext4 than on NTFS. Harmless, but not stable across machines.
- **C# relay:** self-contained linux-x64 publish runs and passes everything but `ctrlc` (added after the first Linux
  runs; fails 4 of 4 on Linux, passes on Windows): after SIGINT it exits 0 with `Shutting down...` but never logs
  `Server stopped`. Likely cause (from the code, not traced): `Program.Main` returns as soon as `Stopped` fires, and
  `Cleanup` logs `Server stopped` only after closing the observer stream and joining the network thread for up to
  1 s, so the process ends with that background thread still in `Cleanup`. The Rust relay passes it on both.

## Benchmarks on Linux (provisional)

Same PC (i7-8700K, 6 cores / 12 threads), Linux in Docker Desktop's VM, 2026-11-28, medians of 3 runs, full runs
(not `--quick`). Other processes stayed under 10 % of the machine in every Linux run. The Windows Python baseline was
taken while other builds used 20-50 % of the CPU; the Windows Rust match run was taken just after the Linux ones
(other load 5-9 %, 40 % during one workload). Raw reports are not committed (`bench.json` per run).

**Match server** (`rinkside-match-harness bench`; req/s, ms, server CPU s per 1000 requests, peak working set MB):

| Workload | metric | Windows Python 3.12 | Windows Rust | Linux Python 3.12 | Linux Python 3.13 | Linux Rust |
|---|---|---|---|---|---|---|
| startup | s | 2.18 | 0.51 | 1.10 | 0.60 | 0.07 |
| idle | working set MB | 47.9 | 10.3 | 44.7 | 41.4 | 12.3 |
| public_reads | req/s | 112 | 3127 | 59 | 283 | 3577 |
| | p99 ms | 1624 | 12.6 | 3532 | 164 | 13.1 |
| | CPU s / 1000 | 10.89 | 0.78 | 19.45 | 4.08 | 0.65 |
| | peak WS MB | 72.3 | 19.4 | 85.6 | 70.9 | 63.5 |
| signed_in | req/s | 783 | 3127 | 635 | 732 | 3243 |
| | p99 ms | 70.1 | 13.6 | 106 | 49.9 | 13.8 |
| | peak WS MB | 53.3 | 21.6 | 63.3 | 60.1 | 26.6 |
| server_posts | req/s | 432 | 567 | 311 | 285 | 302 |
| | p50 / p99 ms | 2.8 / 129 | 10.0 / 89.8 | 1.6 / 185 | 1.5 / 223 | 19.0 / 188 |
| register_login (login) | req/s | 37 | 86 | 65 | 58 | 52 |
| | p50 / p99 ms | 106 / 128 | 44 / 65 | 60 / 86 | 69 / 83 | 70 / 115 |
| | peak WS MB | 112 | 75 | 141 | 138 | 205 |
| tunnel_data (11.86k pkt/s offered, all kept) | p99 ms | 1.2 | 0.5 | 1.0 | 1.0 | 0.7 |
| voice_fanout (2.76k pkt/s) | p99 ms | 1.7 | 0.9 | 2.2 | 2.0 | 1.3 |
| rink_streams_200 | held WS MB | 53.5 | 12.3 | 50.0 | 46.4 | 13.8 |
| spectate_polls_400 | held WS MB | 62.1 | 13.8 | 56.6 | 52.1 | 14.5 |

What stood out on Linux (these runs predate the bench's `MALLOC_ARENA_MAX=2`; causes and fixes in
"Performance gaps on Linux" below):
- Rust's reads are as fast as on Windows (3.6k req/s, 13 ms p99) and 12-60x Python's.
- Memory under concurrency was higher than on Windows: public_reads peaked at 63.5 MB against 19.4 MB, register_login
  at 205 MB against 75 MB, though idle is 12 MB on both.
- server_posts: Rust's p50 was 19 ms against Python's 1.6 ms, with the same p99.
- register/login took 70 ms instead of 44 on Linux for the same CPU.
- Python 3.12 (`python:3.12-slim`) serves public_reads 5x slower than Debian's Python 3.13 on the same machine. Not
  looked into.

## Performance gaps on Linux (2026-11-28)

The bench now runs the server under test with production's `MALLOC_ARENA_MAX=2` on Linux (the `nhl-match` unit has it,
`tools/deploy/setup.sh`), both implementations; a `MALLOC_ARENA_MAX` in the harness's own environment is passed on
instead (96 = glibc's default on 12 cores), and the report states the value. Same PC and Docker VM as above, full runs,
other load under 10 % unless noted.

| Gap | Root cause (evidence) | Fix |
|---|---|---|
| server_posts p50 18 ms (Python 1.5-2.4), Windows 10 ms (Python 2.8) | Result posts commit under the one DB lock (default journal, `synchronous` FULL, as Python; a commit costs 6 ms p50 in the VM: `fsync.py`, 200 commits, the same in `/tmp` and on the volume). The commit and every wait for the lock ran on tokio workers, so a few results in flight parked all 12 workers and the presence and telemetry posts, which take no DB lock, queued behind them. Same p50 with either arena setting, so not the allocator | `db.rs`: `tx` runs in `block_in_place`, and so does a lock wait while a `tx` holds the lock. p50 0.52 ms |
| Handing every contended lock off (first version of that fix) | signed_in takes the lock for the sign-in cache on every request: 3300 -> 2850 req/s (quick runs) | waits behind a read stay on the worker (a flag set during `tx`) |
| register_login peak 173 MB default arenas / 123 MB arenas=2 (Python 138 / 128) | glibc raises its mmap threshold to the largest block freed (up to 32 MB), so after the first hash every scrypt's 16 MB comes from, and stays in, the hashing thread's arena. 48 logins at once (`burst.py`): 1.7 GB resident with default arenas, 443 MB with arenas=2 | `main.rs`: `mallopt` mmap threshold 4 MB, trim threshold 8 MB. Burst: 206 / 202 MB. Bench: 75 / 80 MB |
| Trim threshold | fixing the mmap threshold also fixes the trim threshold at 128 KB: quick runs showed public_reads CPU 0.63 -> 1.00 s/1000 (heaps trimmed and refaulted on every free) | 8 MB (twice the mmap threshold, glibc's own rule). Costs ~2.5 MB idle (12.5 -> 15 MB) |
| scrypt concurrency | unbounded (one per request thread, as Python, whose hashlib releases the GIL) | at most one a core (`hash_password`); the 48-login burst takes the same 0.55 s wall, arenas=2 peak 443 -> 299 MB before the mallopt fix |
| login 70 ms vs 44 on Windows | not the hash: RustCrypto's scrypt (scalar, no SIMD) does 33 ms one at a time, 37 ms four at a time; OpenSSL's via hashlib 35 / 43 ms; byte-identical. The rest is the session commit four logins queue on (see the next row) | next row |
| Commits slower than Python's: login p99, server_posts req/s and p99 | The bundled SQLite (`libsqlite3-sys`, compiled without autoconf) has no `HAVE_FDATASYNC`, so its unix VFS syncs with `fsync`; Debian's libsqlite3 (Python's) imports `fdatasync` (`nm -D`). new_session's transaction alone, 300 commits on the bench volume, 3 interleaved rounds: Rust 8.0-9.2 ms p50, Rust with `fdatasync` 6.6, Python 6.6 (`foreign_keys` off: 7.9-8.8, so not that). Timed inside the server under the bench (4 logins at a time, p50): scrypt 41 ms, the session tx 8-9 ms, the wait for the lock behind other logins' commits 3-8 ms, the user lookup and the post-login reads also wait behind them (mean 4-8 ms and 2-3 ms). That off-CPU queue on the one lock is the p50-minus-CPU gap; Python has the same shape with 6.5 ms commits | `tools/rinkside-rs/.cargo/config.toml`: `LIBSQLITE3_FLAGS = -DHAVE_FDATASYNC=1`. Same durability as Python (SQLite's intended sync; `synchronous` FULL unchanged) |

`MALLOC_ARENA_MAX=2` itself: Rust signed_in 3433 req/s at 0.81 CPU s/1000 with default arenas, 2206 at 1.58 with 2
(Python ~690 at 1.78 either way): two arenas for 12+ threads make allocation contend. Memory is lower with 2
(public_reads peak 48 vs 67 MB). Left as production has it; the Rust unit could run with more arenas now that the
scrypt buffers no longer pile up in them (not measured beyond 2, 4, 12, 96 in quick runs: 4 and 12 sit between).

Linux, before (rust-port 6b2000d) and after (this change); Python 3.13 (`rust:1`); req/s, ms, CPU s / 1000, peak MB:

| Workload | metric | Rust before, arenas 2 | Rust after, arenas 2 | Python, arenas 2 | Rust before, default | Rust after, default | Python, default |
|---|---|---|---|---|---|---|---|
| startup / idle | s / MB | 0.06 / 12.5 | 0.07 / 15.0 | 0.54 / 41.3 | 0.07 / 12.6 | 0.06 / 15.1 | 0.65 / 41.4 |
| public_reads | req/s | 3400 | 3517 | 276 | 3579 | 3881 | 275 |
| | p50 / p99 | 4.31 / 13.6 | 4.18 / 13.6 | 45.0 / 151 | 4.10 / 12.7 | 3.83 / 12.1 | 44.7 / 160 |
| | CPU / peak MB | 0.67 / 43.4 | 0.65 / 48.2 | 4.20 / 53.5 | 0.64 / 63.7 | 0.59 / 66.7 | 4.24 / 70.0 |
| signed_in | req/s | 1838 | 2206 | 692 | 3300 | 3433 | 691 |
| | p50 / p99 | 7.24 / 24.5 | 6.13 / 19.3 | 23.5 / 60.6 | 4.28 / 13.9 | 4.16 / 12.7 | 22.8 / 53.8 |
| | CPU / peak MB | 1.83 / 20.8 | 1.58 / 20.8 | 1.78 / 47.1 | 0.84 / 27.1 | 0.81 / 29.3 | 1.79 / 59.9 |
| server_posts | req/s | 296 | 340 | 369 | 315 | 314 | 273 |
| | p50 / p99 | 18.2 / 167 | **0.52** / 183 | 1.49 / 164 | 18.4 / 166 | **0.54** / 205 | 2.37 / 250 |
| | CPU / peak MB | 0.51 / 14.1 | 0.56 / 17.1 | 1.08 / 42.9 | 0.40 / 16.7 | 0.60 / 21.6 | 1.53 / 44.1 |
| register_login (login) | req/s | 51 | 53 | 53 | 55 | 56 | 47 |
| | p50 / p99 | 66.9 / 123 | 74.4 / 105 | 71.9 / 118 | 68.1 / 119 | 70.4 / 102 | 84.6 / 92.5 |
| | CPU / peak MB | 45.0 / 123 | 39.5 / **79.5** | 51.3 / 128 | 37.2 / 173 | 44.5 / **74.9** | 51.7 / 138 |
| tunnel_data | p99 / peak MB | 0.7 / 12.7 | 0.7 / 15.1 | 1.1 / 41.4 | 0.7 / 12.9 | 0.7 / 15.2 | 23.2 / 41.5 |
| voice_fanout | p99 / peak MB | 1.5 / 12.9 | 1.6 / 15.3 | 2.2 / 41.4 | 1.4 / 13.0 | 1.6 / 15.2 | 2.3 / 41.5 |
| rink_streams_200 | held MB | 13.5 | 14.9 | 45.3 | 14.0 | 16.4 | 46.4 |
| spectate_polls_400 | held MB | 13.3 | 15.6 | 50.9 | 14.8 | 17.3 | 52.1 |

The "before, default" Rust run saw 33 % other load during rink_streams_200; the rest stayed under 10 %. Login CPU per
request moves 37-45 s/1000 between runs of the same binary, so its CPU differences are noise. The server_posts p99
(the result writes themselves, queued on the lock) and its req/s stay bound by the VM's commit time for both servers.
The microbenchmarks (`scryptbench`, `fsync.py`, `burst.py`) were throwaway scripts, not committed.

**fdatasync (rust-port 60cc4f40 against the `.cargo/config.toml` change).** Same PC, other agents building meanwhile
(other load 1-16 %), `bench --only register_login --only server_posts`, 5 interleaved rounds of Python 3.13, Rust
before, Rust after, so 15 runs each (register_login: 60 logins a run); median (min-max, quartiles):

| Workload | metric | Python | Rust before | Rust after |
|---|---|---|---|---|
| register_login | logins/s | 63.0 (52.7-71.6, 59.9-63.8) | 61.3 (53.0-67.9, 58.6-65.0) | **67.8** (63.8-73.9, 66.1-71.1) |
| | p50 ms | 65.2 (50.9-74.8) | 61.8 (54.3-68.0) | **56.4** (50.7-60.0) |
| | p99 ms | 78.9 (74.8-90.0) | 89.4 (74.4-124) | **77.9** (72.1-92.5) |
| | CPU s / 1000, peak MB | 44.3, 121.5 | 41.8, 79.1 | 40.2, 78.7 |
| server_posts | req/s | 369 (352-385, 359-373) | 352 (207-387, 311-370) | **479** (400-500, 441-490) |
| | p50 / p99 ms | 1.47 / 151 (147-187) | 0.57 / 171 (151-1416) | 0.52 / **125** (117-244) |
| | CPU s / 1000, peak MB | 1.08, 42.9 | 0.64, 17.2 | 0.57, 17.2 |

In these runs Rust before was inside Python's spread on logins/s and p50 (the official run's 0.90x was within it
too) but behind on login p99 and server_posts p99; after, every Rust run beat Python's best server_posts run.
public_reads and signed_in, 3 interleaved rounds (9 runs each), before / after: 3249 / 3292 req/s, 2090 / 2145
req/s, same memory; a full bench of each showed no other workload moving outside run-to-run noise.

**Relay** (`rinkside-relay-harness bench`, 4 matches of N players, 20 s, 3 runs, 2026-11-28, bench as of the
drifting player clocks; Windows numbers are also the provisional baselines in `crates/relay-harness/baselines/`).
Other load was high on Windows (23-74 % of the machine, other agents building), low on Linux (2-24 %):

| Players | metric | Windows C# | Windows Rust | Linux C# | Linux Rust |
|---|---|---|---|---|---|
| 2 | CPU % of a core per match | 2.53 | 0.49 | 4.15 | 0.36 |
|  | working set / private MB per match | 40.3 / 12.8 | 6.3 / 1.2 | 53.1 / 9.9 | 3.1 / 0.3 |
|  | tick interval p99 / max ms | 48.3 / 51.2 | 35.3 / 37.9 | 34.7 / 39.4 | 34.6 / 43.3 |
|  | tick jitter sd ms | 5.35 | 0.94 | 0.73 | 0.61 |
|  | input to round p50 / p99 ms | 17.9 / 38.5 | 18.0 / 34.7 | 17.6 / 33.4 | 17.3 / 33.4 |
|  | inputs that missed a tick % | 0.31 | 0.00 | 0.02 | 0.00 |
|  | startup ms | 157 | 11.1 | 152 | 2.1 |
| 3 | CPU % of a core per match | 3.05 | 0.64 | 5.22 | 0.41 |
|  | working set / private MB per match | 42.0 / 14.1 | 6.3 / 1.2 | 55.8 / 12.3 | 3.1 / 0.3 |
|  | tick interval p99 / max ms | 48.6 / 71.4 | 53.7 / 90.1 | 34.6 / 35.6 | 34.5 / 38.3 |
|  | tick jitter sd ms | 5.65 | 6.34 | 0.59 | 0.43 |
|  | input to round p50 / p99 ms | 18.6 / 38.5 | 17.8 / 35.3 | 17.3 / 33.5 | 17.2 / 33.4 |
|  | inputs that missed a tick % | 0.35 | 0.26 | 0.00 | 0.00 |
|  | startup ms | 131 | 9.1 | 149 | 1.6 |
| 6 | CPU % of a core per match | 3.62 | 1.30 | 10.23 | 0.54 |
|  | working set / private MB per match | 43.8 / 15.8 | 6.3 / 1.2 | 57.9 / 14.3 | 3.2 / 0.3 |
|  | tick interval p99 / max ms | 48.0 / 52.7 | 47.0 / 72.7 | 34.6 / 36.6 | 34.7 / 35.4 |
|  | tick jitter sd ms | 5.56 | 4.20 | 0.53 | 0.57 |
|  | input to round p50 / p99 ms | 17.5 / 37.8 | 18.7 / 38.7 | 17.3 / 33.4 | 17.2 / 33.4 |
|  | inputs that missed a tick % | 0.21 | 0.30 | 0.01 | 0.00 |
|  | startup ms | 131 | 15.9 | 148 | 1.1 |

The Rust relay adds no input latency on Linux: both relays put an input in the first tick after it arrives (no
missed ticks), so input-to-round is the wait for the next tick, half a tick at p50 and one tick at p99, the same for
both. The Windows Rust 3- and 6-player rows ran under 53-74 % other load (their tick maxima and missed ticks are that
load); on a quieter Windows run (16-25 % other load) Rust had p99 tick intervals of 35.3 ms and no missed ticks.

The earlier table here had Linux Rust at 31.7 ms p50 against C#'s 7.9 ms. That was the bench: every player sent on
one 30 Hz clock started right after the relays were ready, so the result was where that clock fell against each
relay's tick, which depends on its start-up time (Rust 1 ms, C# about 140 ms). Evidence, Linux, `--same-phase` (the
old schedule) against the default:

- Rust, one clock: input-to-round p50 31 ms, p99 34 ms, 0 % missed ticks; the relay's own telemetry
  (`arrival_offset_ms`, input arrival against the deadline of the tick that took it) put 82 of 88 players' median
  arrival 27-33 ms before their tick, i.e. just after the previous one. Spread clocks: p50 15.6-19 ms, 0 % missed,
  arrivals spread over the whole tick.
- C#, one clock: p50 5.5-18 ms depending on the run (start-up time varies by tens of ms); spread: 17 ms like Rust.
- Code: both relays drain the receive queue at the start of each tick (`process_incoming` /
  `ProcessIncomingPackets`), the receive thread queues a datagram as soon as it is read, and both default loops start
  their deadlines when the tick thread starts, so an input that arrives before a tick's start makes that tick; players
  whose median arrived after the scheduled deadline but before the late-running tick still made it.

The spread clocks also raise the relays' CPU against the old bench (Linux 6 players: C# 3.4 to 8-10 %, Rust 0.3 to
0.5 %): inputs now arrive spread over the tick, as real players' do, rather than in one burst, so the receive threads
wake more often (inferred from the change, not profiled).

With the precise clock (`NHL_DEDICATED_TICKCLOCK=1`, 1 run of 20 s each) the four agree as well: input-to-round
p50 17.3-17.9 ms and p99 33.4-34.9 ms at 2, 3 and 6 players, tick interval p99 34.3-34.9 ms, missed ticks 0.03 %
at most. Both precise clocks spin to the deadline and then drain the queue, so they too take every input that
arrived before the tick.

## glibc and the deploy build

Symbol versions the trixie-built binaries need (`objdump -T`):

| Binary | Highest glibc version | Symbols |
|---|---|---|
| `rinkside-match`, `rinkside-bot`, `rinkside-relay`, `rinkside-data` | GLIBC_2.34 | `__libc_start_main`, `pthread_*`, `dl*` (glibc 2.34 merged libpthread and libdl into libc) |
| `rinkside-node` (and the harnesses) | GLIBC_2.34, plus GLIBC_2.39 **weak** | `pidfd_spawnp`, `pidfd_getpid`: std's process spawning, weak, so a missing one makes std fall back |

Libraries: `libc.so.6`, `libm.so.6`, `libgcc_s.so.1`, `ld-linux-x86-64.so.2`; no OpenSSL (ureq uses rustls), SQLite is
bundled, zlib is static.

So a binary built on trixie runs on **glibc 2.34 or newer**: Debian 12 (2.36), Ubuntu 22.04 (2.35) and 24.04 (2.39).
Tested: all five binaries start in `mcr.microsoft.com/dotnet/runtime-deps:8.0` (Debian 12, glibc 2.36). There
`rinkside-node` prints one line to stderr at every start,

    rinkside-node: /lib/x86_64-linux-gnu/libc.so.6: weak version `GLIBC_2.39' not found (required by rinkside-node)

and then runs. It does not run on Ubuntu 20.04 (2.31) or Debian 11 (2.31).

Note: the local `python:3.12-slim` image is Debian 13 (glibc 2.41) now; the tag moved from bookworm to trixie. A
staging host that pulled it earlier may still have the bookworm one.

Recipe, from the most to the least portable:

1. **Build on the oldest system you deploy to** (Ubuntu 22.04, as `ci-linux.yml` does for the launcher, or a
   `rust:1-bookworm` image). The binary then needs at most that glibc and has no weak 2.39 reference, so no warning.
   Not tried here: no such image or WSL distro is on this PC and pulling one was out of bounds.
2. **Static musl** (`x86_64-unknown-linux-musl`): runs on any x86-64 Linux. Needs `rustup target add
   x86_64-unknown-linux-musl` (a download from the Rust project, not crates.io) and a musl C compiler for the bundled
   SQLite and zlib (`musl-tools`). musl's allocator is slower than glibc's under many threads, and `malloc_trim`
   compiles out (`target_env = "gnu"` only). Not tried, for the same reason.
3. **Build on trixie** (what this run did): fine for Ubuntu 22.04+ and Debian 12+, with the one warning line from
   `rinkside-node` on glibc older than 2.39.

The production VM may also be ARM (`setup.sh` picks `linux-arm64` or `linux-x64` from `uname -m`): an
`aarch64-unknown-linux-gnu` build is needed then. Not built or tested here.
