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
| Build: every server and tool crate | clean, no warnings; `rinkside-blaze-harness` is Windows-only by design (see below) | clean |
| Match harness `conformance --impl python` (other impl Rust) | 143/143 | 143/143 |
| Match harness `conformance --impl rust` (other impl Python) | 143/143, 0 skipped | 142 + 1 skip |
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
| `blaze-harness` | builds and runs | `compile_error!`: its sampler, machine facts and child handling are Windows APIs only. Porting them is the same work as the relay harness's `procstat.rs`; not done |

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

What stands out on Linux:
- Rust's reads are as fast as on Windows (3.6k req/s, 13 ms p99) and 12-60x Python's.
- **Memory under concurrency is higher than on Windows**: public_reads peaks at 63.5 MB against 19.4 MB, register_login
  at 205 MB against 75 MB, though idle is 12 MB on both. That is the shape of glibc's per-thread malloc arenas keeping
  freed memory (inferred, not measured further); `MALLOC_ARENA_MAX=2` in the unit's environment is the usual knob.
- server_posts (writes to SQLite) is about 300 req/s for both servers on Linux against 567 for Rust on Windows: the
  Docker VM's disk syncs bound it (inferred). Rust's p50 there is 19 ms against Python's 1.6 ms while their p99 is
  the same, so Rust's fast posts (presence, telemetry) seem to wait behind the result writes (inferred).
- register/login (scrypt, n = 2^14, 16 MiB a hash) costs the same CPU on both systems but takes 70 ms instead of 44
  on Linux (inferred: the 16 MiB buffer is mapped and faulted in fresh for every hash).
- Python 3.12 (`python:3.12-slim`) serves public_reads 5x slower than Debian's Python 3.13 on the same machine. Not
  looked into.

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
