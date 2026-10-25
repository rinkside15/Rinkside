# Online FPS and pacing audit

Static review on 2026-10-25, Vulkan FSI. No build, game run, or two-PC test
was performed. Online simulation correctness at high FPS remains a runtime
validation requirement, not a result of this review.

## Limits and clock ownership

| Source | Effect / disposition |
| --- | --- |
| `src/frame_pacing.cpp` | `Configure` reads the saved cap, then `NHL_FPS_CAP`. It has no native-online gate. The swap-queue hook rewrites interval bits 8-11 for every swap, including online matches changing their own interval. |
| Guest D3D present | Read generated `sub_827F0F38` and `sub_827F0D88` in the main checkout. The latter extracts the interval and schedules against the last flip/current vblank. Keeping the hook here covers guest interval changes without changing gameplay code. |
| Host V-Sync | Startup forces it on, then loads the persisted choice. Previously Uncapped left it enabled. Uncapped now turns it off after loading settings, without changing the saved V-Sync preference. Numeric caps continue to respect that preference. |
| SDK vblank worker | Read the applied SDK `graphics_system.cpp` in the main checkout. An overridden rate is independent of host V-Sync; the worker uses `QueryRealGuestTickCount` and sleeps 1 ms between checks. Numeric caps use two vblanks per frame up to 500 FPS; Uncapped uses interval 1 at 1000 Hz. Thus the existing Uncapped mode still has an approximate 1000 FPS ceiling and timer quantization. |
| Native online (`NHL_ONLINE`) | The native Blaze/XNet/P2P implementation does not install a virtual clock, select an FPS cap, or change the guest time scalar. Socket readiness waits, peer latency, and guest synchronization can still stall play. No packet cadence, timestamps, input sampling, or simulation behavior was changed. |
| Lockstep (`NHL_NETPLAY`) | A separate mode. `OnFrame` blocks at `VdSwap` for peer input and increments the frame number. `NetplayGuestTicks` derives time from that number, normally at 30 FPS, and input-manager updates also move to this boundary. Applying a higher cap here risks accelerated time even when peers agree. `Configure` now leaves its existing pacing alone and warns when a nonzero cap is requested. |
| Launcher | PLAY ONLINE sets server/tunnel/account environment, but does not set an FPS cap or V-Sync. It formerly forced `NHL_ONLINE_TRACE=1`; that override was removed. Explicit tracing supplied by the environment remains available. |
| App sleeps | The `Sleep` calls in `nhllegacy_app.h` are delayed dump/scan/PGO helpers on worker threads. They are not a normal main-loop frame limiter. |

The existing Play Now evidence in `frame_pacing.cpp` supports guest-clock-driven
simulation offline. Native online uses that same host-derived clock, whereas
lockstep explicitly replaces it. This establishes which clock the host supplies;
it does not prove every guest online subsystem is independent of render cadence.
Ranked peer sync, timer rate, and input behavior must be tested with unlike FPS
settings on the two PCs before declaring high-FPS online validated.

## Changes and risks

- Uncapped bypasses host V-Sync offline and native online. Risk: tearing and
  higher GPU/power use. Numeric caps above refresh still require V-Sync off.
- Positive environment caps are bounded before multiplication, avoiding signed
  overflow from extreme values. Persisted caps were already bounded to 500.
- Lockstep ignores presentation-cap overrides. It retains its virtual clock,
  peer barriers, and current pacing; it does not gain independent rendering.
  True independent presentation needs a simulation boundary separate from
  `VdSwap` and corresponding input/clock changes, outside this safe patch.
- Launcher tracing is opt-in. Level 1 was already quieter than level 2 packet
  tracing, but still logs Live import traffic. UDP counters now return before
  taking a mutex or updating their map when tracing is off. Risk: less default
  diagnostic detail; enable `NHL_ONLINE_TRACE=1` (or 2) to investigate networking.
- Chat presentation caches history until its revision or visible message limit
  changes. Fade/layout still update every frame. This avoids the history mutex,
  vector allocation and string copies every present. Risk: stale chat if a future
  mutation fails to increment `Revision`; current add/clear paths increment it.

## Defaults and deferred work

Keep `fps_cap=0` and existing V-Sync defaults for new installs. A forced 60 FPS
would also raise menus from 30; a refresh-matched default needs reliable display
selection and evidence across 60/120/144/165 Hz, VRR, weak GPUs, menus, and online.
There is no measured universally better default from this static review.

- Do not move guest network calls to workers indiscriminately: socket errors,
  overlapped completion and guest locking depend on their current semantics.
  Friends enumeration waits up to 1500 ms; invite acknowledgments can wait
  700 ms per attempt. These are interaction paths worth profiling, not a safe
  frame-loop rewrite without lifecycle tests.
- Name-tag HTTP is already on a worker outside its directory mutex; favorite
  schedule fetching is on a worker too. Chat sends queue on the UI side and are
  dispatched by the guest Blaze pump, with no UI-thread HTTP.
- Shader seeding already merges before guest launch; missing pipeline coverage
  still causes first-use compilation. Capture broader seeds and validate cache
  compatibility rather than enabling unsafe asynchronous shader substitution.
- Do not change P-core affinity or thread priorities without hardware traces.
  Affinity is already enabled for hybrid CPUs; thread probes are opt-in.
- The SDK's 1 ms vblank sleep can introduce jitter. Timer-resolution requests,
  waitable timers, catch-up behavior and spin tails need measured SDK changes;
  none were made in the read-only SDK checkout.
- GPU readback/fence and FSI command-processing costs remain. Existing performance
  notes identify substantial draw-submission costs; uncapping cannot remove
  those bottlenecks. No rendering correctness tradeoffs were introduced.

## Validation checklist

1. Offline: fresh/default settings and saved numeric caps; menus, Play Now,
   replays, pause, audio, input, game-clock rate and frame-time spikes.
2. Uncapped: start with saved V-Sync on, select Uncapped and restart. Verify
   V-Sync is disabled and FPS can exceed refresh when hardware permits. Test
   both the launcher setting and `NHL_FPS_CAP=-1`; compare elapsed game time.
3. Numeric caps: test 60/120/144 with V-Sync on/off; confirm expected refresh
   limit and restart persistence. Also test an extreme positive environment
   value to confirm no arithmetic overflow.
4. Ranked online against another PC: one default/60, the other uncapped; swap
   host roles, then both uncapped. Compare wall/game clocks, movement, puck
   behavior, input responsiveness, packet loss, disconnects and match results
   through a complete game. Record FPS and frame-time percentiles.
5. Lockstep: request Uncapped and verify the startup warning, unchanged virtual
   clock and peer synchronization. Repeat with numeric cap and default.
6. Chat: send/receive, open/close history, fading, disconnect/rejoin clearing,
   tag styles and resize. Confirm no default online traces; explicitly enable
   trace levels 1/2 and confirm diagnostics remain available.

Validation performed here: source/call-path review and `git diff --check`.
Compilation and runtime validation remain outstanding as requested (no full build).
