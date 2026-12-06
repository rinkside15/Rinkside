# CPU use: levers found from code and existing profiles (exp/perf-cpu)

2026-11-06. Written from code and existing profiles; the estimates below were
then measured (see "Measured").

## Where the CPU goes (existing data)

Source: `D:\rinkside-wt\perf\results\p1` (i7-8700K, opt build, CPU-vs-CPU Play
Now, uncapped, 150 s): `base1/bench.txt`, and the sim-thread sampler
(`prof1/simprof_stacks.folded`, 0.5 ms grid, 4818 ticks), symbolized with that
build's `nhllegacy.map`.

- **Whole process in gameplay: 4.85-4.88 cores** (base1, pin1) at ~122 fps
  uncapped, ~1600-1700 draws/frame. The command processor thread was
  5.5 ms/frame (~0.67 core).
- **Menus: 220-550 fps** uncapped (`[nhl-vk-fps]`, 52-62 draws/frame). The game
  asks for 30 fps there (present interval 2). Uncapped is the default
  (`kDefaultFpsCap = -1`, a01cb5a) and also turns V-Sync off.
- **Sim thread:** a 30 Hz tick (62 samples x 0.5 ms per tick). In live play
  ~45% of its samples sit in a real `SleepEx` (guest Sleep, sub_83067720 ->
  KeDelayExecutionThread), so it is idle, not spinning.
- **Input polling on the sim thread:** `NhlXamInputGetState` +
  `XamInputGetCapabilities` are 12,351 of the sim thread's live-play samples,
  ~1.6 ms per tick and ~22% of the busy part of the tick's main pass.
  Most of it is `PostMessageW`, 4.6% of all sim-thread samples. Cause: the
  SDK's SDL driver (`sdl_input_driver.cpp` `QueueControllerUpdate`) posts an
  `SDL_PumpEvents` to the UI thread on **every** call, so the UI thread also
  pumps SDL continuously.
- **Global lock:** in the `ai1` phase (7.6 ms of the 10 ms A tick), 31% of
  samples are inside `_Mtx_lock`, 94% of those blocked in the kernel (lock
  contention). Callers: `sub_827009C8` (free-list pop, 19%), `sub_827009A8`
  (push), `sub_82700C20`, `sub_827005B8`, `sub_826FE778`, `sub_826FDB20`/
  `DBC8`. Each is `mfmsr; mtmsrd r13; lwarx ... stwcx.; mtmsrd`. The codegen
  makes `mfmsr` `REX_CHECK_GLOBAL_LOCK()`, which **takes the global recursive
  mutex only to read a counter**, then `mtmsrd r13` takes it again. So every
  free-list operation locks the contended mutex twice. (Other phases: pass
  2.7%, ai0 8.9%.)

## What changed on this branch

| commit | change | A/B switch | estimate |
|---|---|---|---|
| 3560b29 | A pad poll's answer (state and capabilities) is reused for 4 ms per thread and pad (`src/input_block.cpp`, `src/netplay_hooks.cpp`) | `NHL_INPUT_POLL_MS=0` = old | sim thread -1.0 to -1.5 ms CPU per tick; the UI thread stops pumping SDL nonstop (its share is unmeasured) |
| 3e9ed66 | Uncapped menus wait 7 of the 1000 Hz guest vblanks per frame (~143 fps) and skip the early vblank; gameplay stays uncapped (`src/frame_pacing.cpp`) | `NHL_MENU_UNCAPPED=1` = old | menu frames -40% to -74% (from 240-550 fps), menu process CPU roughly in proportion |
| (this commit) | `sdk/rexglue-global-lock-depth.patch`: `mfmsr` reads a thread-local lock depth; `mtmsrd` keeps the same mutex | none (codegen) | half the mutex acquisitions in free-list ops; ai1 lock wait 2.4 ms -> ~1.2 ms per tick if contention scales with acquisitions; range 0.5-1.5 ms |

Why the lock change is exact: a thread can only enter the lock if it holds the
mutex, so the old global count, read with the mutex held, always equalled the
reader's own depth. A thread-local depth gives the same value without the
wait. `mtmsrd r13` still takes the same recursive mutex, so mutual exclusion
between guest critical sections, and with host code using
`global_critical_region`, is unchanged. Real hardware's `mfmsr` doesn't block
either.

Input reuse: lockstep pads come from `netplay::GetState` and the scripted pad
from `dev_pad::GetState` before the cache, so neither path is affected. Only real
local pads are reused, and their sampling time was already asynchronous. The
added latency is 0-4 ms (2 ms mean).

None of the three changes touches what the simulation computes. The lock
change alters only thread timing.

## Applying the lock patch

The template is compiled into `rexglue.exe`. `scripts\build\setup_sdk.ps1` applies
the patch; then rebuild and reinstall the SDK and rerun codegen. That changes
`generated/default/nhllegacy_init.h` (lines ~291-313) and nothing else.
Build-tested here with a private copy of `generated/` with that block edited
by hand to the template's text (the block has no template variables). The
shared SDK checkout and `D:\rinkside\generated` were not touched.

## Measured (2026-11-06, i7-8700K)

`bench_playnow.ps1`, 20 s of live play per run, window focused in every run,
two runs per row in ABAB order (raw: `out\bench\ab3-*`):

| | A ms base | A ms lock | cores base | cores lock |
|---|---|---|---|---|
| `-FpsCap 60` | 8.30, 8.11 | 7.22, 6.90 (-14%) | 3.86, 3.77 | 3.68, 3.65 |
| uncapped | 10.10, 9.94 | 8.71, 8.92 (-12%) | 4.88, 4.83 | 4.80, 4.80 |

- The input+menu build (`src`) alone: A 8.42, 8.24 ms at 60 fps, no gain. The
  bench's scripted pad may skip the input cache, so the input change is
  unmeasured, not refuted; it needs a run with a real pad.
- Menus uncapped (interval-2 seconds in the same logs): base median ~300 fps
  (peaks ~980), lock ~143. Menu CPU itself was not sampled.
- Determinism: a full two-copy Team Play match on the lock build (one-minute
  periods, through the final horn to the box score) was identical on every
  tick, 49..16636 (`spec-integrate\results\perf-lock-1`).
- A build copied out of its build dir needs `rexruntime.dll` and
  `amd_fidelityfx_vk.dll` beside it.

### Spinning threads and free lists (2026-11-06, evening)

A profile (`NHL_CPU_SAMPLE` plus each thread's CPU time from Windows, which
counts spinning inside `ntdll` calls the sampler files as waits) found two
threads spinning at 60 fps: the SDK timer thread (99% of a core: the 1 ms
KeTimeStampBundle timer keeps every deadline inside its 1.5 ms yield-spin tail)
and the guest render thread (93-97%: about 60% of its samples were the GPU wait
poll, sub_827E2BC8). Fixes: 163bbb1 (poll sleep), f591913 (timer patch), dee1aaf
(free lists).

One exe (dee1aaf's build), before = the restored-source runtime with
`NHL_GPU_POLL_SLEEP=0,NHL_FREELIST_LOCK=global`, after = the timer-patched
runtime with everything on; `-FpsCap 60`, 25 s each, ABAB (raw: `out\bench\fast-*`,
`D:\rinkside-wt\perf-cpu\fast`):

| | before | after |
|---|---|---|
| game CPU | 3.80, 3.68 cores | 1.94, 2.04 cores (-47%) |
| timer thread | 98.9%, 99% | under the top 6 |
| render thread | 93.2%, 92.9% | 26.9%, 26.1% |
| A mean | 6.78, 5.25 ms | 5.86, 5.94 ms |
| A p95 | 8.70, 8.71 ms | 7.62, 7.70 ms |

- The A means are within noise of each other (before2 had a 18.5 ms outlier and
  a low mean), so the free-list change shows no measured mean gain; p95 fell 12%.
- Determinism: two copies of the after build, one-minute periods, 150 s of play
  (`spec-integrate\results\perf-fl-1`): every hash equal from index 51 to 4782.
  Index 50 "differs" only because p1 numbered its first row (the load tick, 5 s
  before kickoff) one higher than p2: p1's rows 50 and 51 equal p2's 49 and 50.
- The match rig (`otp_match.ps1`) needs the exe inside its own repo, named
  `nhllegacy.exe` (it joins `-Exe` to the repo path and finds copies by name);
  use the spec-integrate rig, whose menu walk matches the installed pack.

## Measuring (one game at a time, take the run lock)

Builds: `D:\rinkside-wt\perf-cpu\nhllegacy-base.exe` (3115a30),
`nhllegacy-src.exe` (input and menu changes), `nhllegacy-lock.exe` (all three).
Run ABAB, two runs each, after one warm-up run (it fills this worktree's
`out\bench\cache-warm` pipeline cache):

```powershell
$g = "D:\rinkside\out\build\win-amd64-vk-ffx\game"; $p = "D:\rinkside-wt\perf\repo\out\bench\profile-template"
cd D:\rinkside-wt\perf-cpu\repo
# per-tick CPU + whole-process cores, gameplay
powershell -File scripts\e2e\bench_playnow.ps1 -GameRoot $g -Profile $p -Exe D:\rinkside-wt\perf-cpu\nhllegacy-base.exe -Env "NHL_PROBE=1" -Tag base1
powershell -File scripts\e2e\bench_playnow.ps1 -GameRoot $g -Profile $p -Exe D:\rinkside-wt\perf-cpu\nhllegacy-lock.exe -Env "NHL_PROBE=1" -Tag lock1
# same exe, old input path / old menu pacing
powershell -File scripts\e2e\bench_playnow.ps1 -GameRoot $g -Profile $p -Exe D:\rinkside-wt\perf-cpu\nhllegacy-src.exe -Env "NHL_PROBE=1,NHL_INPUT_POLL_MS=0" -Tag poll0
# determinism, final build
powershell -File scripts\e2e\otp_match.ps1 -Out D:\rinkside-wt\perf-cpu\otp -Exe D:\rinkside-wt\perf-cpu\nhllegacy-lock.exe -GameRoot $g -Lock D:\rinkside-wt\game-run-d.lock -Env "NHL_PROBE=1,NHL_DET_CAMGATE=1"
```

Compare "game CPU ... cores" and the `A ms` line in each `bench.txt`. For menus,
read `[nhl-vk-fps]` before "in gameplay" in `bench.log` and sample
`(Get-Process nhllegacy).TotalProcessorTime` over 30 s at the main menu with
and without `NHL_MENU_UNCAPPED=1`. Per-thread CPU:
`(Get-Process nhllegacy).Threads | Sort-Object TotalProcessorTime -Descending | Select -First 12 Id,TotalProcessorTime`.

## Next levers (ranked by expected gain)

1. **Default frame cap** (a decision for the user): Uncapped renders gameplay at
   ~122 fps with V-Sync off. A 60 cap roughly halves render work per second
   (command processor ~0.67 -> ~0.33 core, plus the guest render thread and
   the driver): estimate 4.85 -> ~3 cores. Low technical risk. Lockstep
   netplay ignores the cap.
2. **Lock-free push/counters for the allocator** (built, untested;
   `src/freelist_lock.cpp`, exe `D:\rinkside-wt\perf-cpu\freelist\nhllegacy.exe`,
   `NHL_FREELIST_LOCK=global` = old path in the same exe).
   - `stwcx.` is a value CAS against what `lwarx` loaded
     (`emitAtomicStoreConditional`, rexglue-sdk `src/codegen/builders/helpers.h`),
     not a reservation, so a lock-free pop would be ABA-exposed. The global
     mutex (`mtmsrd r13`) is what protects it today.
   - On the console `mtmsrd` only masks interrupts on one hardware thread, so the
     game can rely only on each `lwarx`/`stwcx.` pair being atomic. A value CAS
     gives that unless the stored value depends on memory read inside the pair.
   - Scan of all 802 `lwarx`/`ldarx` sections (all under `mtmsrd r13`): exactly
     one loads memory inside: the pop `sub_827009C8` (`lwzx r6,r4,r8`, head->next).
     The push `sub_827009A8` stores node->next into its own node. The other 800
     are register-only (529 add/inc, 180 exchange, 48 compare-and-store for
     32-bit; 43 for 64-bit).
   - Lists: generic intrusive LIFO, head pointer and next offset as arguments.
     Heads include pool+0 (next offset at pool+280, via `sub_82700C20`), pool+128
     (offset 4, refill and pages via `sub_82700AE0`/`BA0`), obj+128/640/1024/4096
     (`sub_826FEC78`, `sub_826FED18`, `sub_826FF758`, `sub_826FFF58`,
     `sub_8323AAF8`, `sub_82E30A68`, `sub_82C1FC28`). They are per-pool, not
     per-thread. Other removers: `sub_82700A10` (exchange head with 0). Counters:
     obj+4 refcount (`sub_82700908`), pool+288 (`sub_82700C20`),
     [x+4]+32 (`sub_826FDB20`/`DBC8`). 64-bit tagged lists (tag:hi, node:lo):
     push `sub_826FE700`, take-all with a tag bump `sub_826FE778`.
   - Host `global_critical_region` users (kernel objects, filesystem, audio, GPU
     shared memory, xmemory) don't touch these game structures.
   - Change: the push, the counters and the tagged push run lock-free, as copies
     of the generated bodies minus the lock lines (`sub_827009A8`, `82700908`,
     `82700C20`, `826FDB20`, `826FE700`). The pop and `sub_82700A10` stay under
     the global lock. While a pop holds it, nothing else can remove a node and a
     push can't bring back the head it loaded (the node would have to be freed
     twice), so its CAS fails exactly when a reservation would.
   - Profile share (ai1, pre-lock-depth, `report-live.txt` "DLL time charged"):
     the hooked functions 10.3% (C20 3.0, 9A8 2.35, 908 2.1, FDB20 1.6, FE700
     1.3); the pop, still locked, 8.4%. Estimate: tick -0.2 to -0.6 ms. Not
     measured.
   - Next, if this pays: give the pop a lock striped by head address. Then every
     remover of those heads (any exchange or compare-and-store among the other 228
     32-bit sites) must take the same stripe, so they have to be traced first.

   Test (one game at a time, run lock as above):

   ```powershell
   $g = "D:\rinkside\out\build\win-amd64-vk-ffx\game"; $p = "D:\rinkside-wt\perf\repo\out\bench\profile-template"
   $x = "D:\rinkside-wt\perf-cpu\freelist\nhllegacy.exe"
   cd D:\rinkside-wt\perf-cpu\repo
   # ABAB, after one warm-up run; log must show "[freelist] push/counters lock-free" (B) or "...global lock" (A)
   powershell -File scripts\e2e\bench_playnow.ps1 -GameRoot $g -Profile $p -Exe $x -FpsCap 60 -Env "NHL_PROBE=1,NHL_FREELIST_LOCK=global" -Tag fl-off1
   powershell -File scripts\e2e\bench_playnow.ps1 -GameRoot $g -Profile $p -Exe $x -FpsCap 60 -Env "NHL_PROBE=1" -Tag fl-on1
   powershell -File scripts\e2e\bench_playnow.ps1 -GameRoot $g -Profile $p -Exe $x -FpsCap 60 -Env "NHL_PROBE=1,NHL_FREELIST_LOCK=global" -Tag fl-off2
   powershell -File scripts\e2e\bench_playnow.ps1 -GameRoot $g -Profile $p -Exe $x -FpsCap 60 -Env "NHL_PROBE=1" -Tag fl-on2
   # determinism: two-copy match, switch on
   powershell -File scripts\e2e\otp_match.ps1 -Out D:\rinkside-wt\perf-cpu\otp-freelist -Exe $x -GameRoot $g -Lock D:\rinkside-wt\game-run-d.lock -Env "NHL_PROBE=1,NHL_DET_CAMGATE=1"
   ```
3. **Per-thread CPU breakdown** (measurement, no code): ~3 of the 4.85 cores
   are not the sim or command threads. Candidates: guest workers in
   `KeDelayExecutionThread(0)`, which for normal-priority threads is a yield
   loop (`xthread.cpp` `Delay`), the Vulkan submit worker, audio.
4. Register-as-local codegen (`documentation/archive/netcode-research/perf-codegen-locals.md` on
   exp/perf-codegen): 6-8% of A from one baseline run. Small, and needs the
   PPCContext layout workaround.
5. Already tried, no gain: pinning the sim thread (pin1: A 9.05 vs 8.06 ms),
   `-mtune`, the command-processor micro-caches (documentation/archive/cpu-perf-optimization-plan.md).
