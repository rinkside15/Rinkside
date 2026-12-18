# Build speed

Four changes, measured together on branch integrate/build-speed:

1. **One build path and shared caches** (this file). Every checkout builds
   through one view path, so objects and ThinLTO backends are shared between
   worktrees through ccache and the lld ThinLTO cache.
2. **A precompiled header for the hand-written sources**, and line tables only
   for generated code in the dev build (`documentation/workflows/build-speed-src.md`).
3. **Codegen in seconds** instead of minutes, with the same output
   (`documentation/workflows/build-speed-codegen.md`). It is an SDK patch: it takes effect only
   after `scripts\build\setup_sdk.ps1` re-applies the patches and the SDK is rebuilt.
4. **No network in configure**: glslang and plume's DXC binaries are cloned
   from local mirrors.

Every game build script (`_build_vk_opt.bat`, `_build_vk_pgogen.bat`,
`_build_vk_pgo.bat`, `_game_ffx_build.bat`) now:

1. **Builds through one view path.** The script re-runs itself through
   `scripts\build\build_view.ps1`, which points a junction (default
   `<drive>:\rinkside-view`, set `RINKSIDE_BUILD_VIEW`) at the checkout being
   built and runs the script from there. Every checkout then compiles and
   links with the same paths, so its objects and link inputs are byte-identical
   to every other checkout's and the caches below hit across worktrees.
   A lock file (`<view>.lock`) keeps two builds from retargeting the view under
   each other: a second build waits (`[view] waiting ...`). The OS releases the
   lock when the build exits, however it exits.
   The PGO scripts skip this step and build in place: clang names a profile's
   static functions by their full source path, so a profile captured at one
   path silently misses every static function when used at another (and the
   scripts silence that warning). They still get the caches below.
2. **Caches compiles with ccache** when `ccache` is on PATH (direct + depend
   mode, `cache_dir=%RINKSIDE_CACHE_DIR%\ccache`, 20 GB cap). Without ccache
   the scripts configure exactly as before. `CCACHE_DISABLE=1` bypasses it.
   Precompiled headers are left without header mtimes (`-fno-pch-timestamp`)
   and ccache runs with `sloppiness=pch_defines,time_macros`, so the PCH and
   every source built with it (ours and glslang's) are cached too.
3. **Caches ThinLTO backends** (`/lldltocache`, 10 GB cap) and runs them on all
   hardware threads (`/opt:lldltojobs=all`; the default was one per core).
   The dev build links the SDK's ThinLTO bitcode too, so it uses the cache.
4. **Clones glslang and dxc-bin from local mirrors.** FetchContent cloned both
   from GitHub into every new build dir (15-66 s each, depending on the
   network). `_env.bat` makes each mirror once
   (`%RINKSIDE_CACHE_DIR%\git\<name>.git`) and redirects the URLs to them.
5. `_game_ffx_build.bat` **configures only a new build dir** (Ninja reruns CMake
   by itself when a CMake file changes) and works from any directory.

## Numbers (i7-8700K, 12 threads, 2026-11-04)

Wall seconds through the scripts, configure included. CPU load before each run
was 4-20% (other agents' single-core work). "Before" is the original scripts,
built at the same path.

| Opt build (`_build_vk_opt.bat`)          | Before    | After  |
|------------------------------------------|----------:|-------:|
| New worktree's first build (warm caches) | 563       | 31     |
| One-line src change                      | 165-186   | 12.1   |
| No-op                                    | 1.6       | 2.4    |
| Clean build, cold caches                 | 563       | 545 (ccache off, empty ThinLTO cache) |

| Dev build (`_game_ffx_build.bat`)        | Before    | After  |
|------------------------------------------|----------:|-------:|
| New worktree's first build (warm caches) | 551       | 24.3   |
| One-line src change                      | 13.9      | 5.4    |
| No-op                                    | 3.2       | 2.3    |
| Clean build, cold caches                 | 551       | 534 (built in two halves, 268 + 265 s, ccache on) |

| Codegen (`rexglue codegen`, one core)    | Before    | After  |
|------------------------------------------|----------:|-------:|
| CPU time                                 | 963 CPU-s | 22-25 CPU-s |
| Rerun with unchanged output              | rewrote all 185 files (read from the code), so a full generated rebuild | touches no file |

- A new worktree's opt build is ~12 s of configure, ~15 s of Ninja (every
  compile a cache hit, link 4 s from the ThinLTO cache) and ~3 s of vcvars and
  PowerShell. Before the DXC mirror it took 43 s; before the PCH was cacheable,
  it also recompiled 82 PCH users.
- The first build after a change to many sources (for example a merge) misses
  the ThinLTO cache for the changed modules and the ones that import from them:
  158 s for the first build of this branch, 91 s of it the link.
- A cold clean build is still dominated by the 183 generated files at -O3
  (~4,000 CPU-s); only the link got faster (176 s to 130 s). A relink of
  everything with the ThinLTO cache off takes 146 s.
- The dev clean build without ccache went from 527.6 s to 460.5 s with the PCH
  and line tables (paired, `documentation/workflows/build-speed-src.md`); ccache's depend mode adds
  some overhead on a cold miss.

## Output identity

Checked with a per-section sha256 and a whole-file compare with TimeDateStamp
and CheckSum zeroed:

- The opt exe of this branch is byte-identical to the original scripts' exe for
  the same source at the same path (no PCH, no caches): from the first build,
  from a new worktree built entirely from the caches, after a one-line change
  was reverted, and when relinked with the ThinLTO cache off.
- Dev exes from two worktrees differ only in the link timestamp in the debug
  directory. Against a dev build without the PCH, `.text` differs only in
  RIP-relative displacements (two constants swap places;
  `documentation/workflows/build-speed-src.md`).
- Codegen output is byte-identical to the original tool's.

**Deviation:** source paths embedded in the exe (`__FILE__` in log and assert
messages, the PDB path) now name the view (`D:/rinkside-view/online/client/social/chat.cpp`)
instead of the checkout (`D:/rinkside-wt/<id>/repo/online/client/social/chat.cpp`). Code and data
are otherwise as the original scripts would build them at that path. A
debugger opens sources through the view, which points at the checkout built
last; retarget it or map the source path when debugging another checkout.

## Using it

- Existing build dirs were configured at the checkout path and keep building
  there (no sharing). Delete `out\build\<dir>` once to move a checkout onto the
  view; CMake refuses to reconfigure a build dir created at another path.
- Build through the scripts, not `cmake --build out\build\<dir>` or `ninja`.
  A build dir's `build.ninja` names sources by the view path, so a direct
  build compiles whichever checkout the view points at, which may be another
  worktree. Before a direct build (e.g. `--target nhllegacy_codegen`), check
  `(Get-Item <view>).Target`.
- `RINKSIDE_BUILD_VIEW=off` builds in place, as before.
- `RINKSIDE_CACHE_DIR` (default `%LOCALAPPDATA%\rinkside-build-cache`) holds
  `ccache\`, `thinlto\` and `git\*.git`. Clear the caches by deleting the
  folder, or `ccache -d <dir>\ccache -C` for ccache alone. Both caches trim
  themselves to their caps. Stats: `ccache -d <dir>\ccache -s`.
- The mirrors are never refreshed. If CMakeLists.txt or plume moves glslang or
  dxc-bin to a newer tag or commit, run `git -C <dir>\git\<name>.git fetch` once.
- Cache settings are baked in at configure time: delete the build dir after
  installing or removing ccache.
- The codegen speed-up needs `scripts\build\setup_sdk.ps1` and an SDK rebuild and
  reinstall; until then `rexglue.exe` is the old one.
