# Build speed: shared view path and caches

Every game build script (`_build_vk_opt.bat`, `_build_vk_pgogen.bat`,
`_build_vk_pgo.bat`, `_game_ffx_build.bat`) now:

1. **Builds through one view path.** The script re-runs itself through
   `scripts\build_view.ps1`, which points a junction (default
   `<drive>:\rinkside-view`, set `RINKSIDE_BUILD_VIEW`) at the checkout being
   built and runs the script from there. Every checkout then compiles and
   links with the same paths, so its objects and link inputs are byte-identical
   to every other checkout's and the caches below hit across worktrees.
   A lock file (`<view>.lock`) keeps two builds from retargeting the view under
   each other: a second build waits (`[view] waiting ...`). The OS releases the
   lock when the build exits, however it exits.
2. **Caches compiles with ccache** when `ccache` is on PATH (direct + depend
   mode, `cache_dir=%RINKSIDE_CACHE_DIR%\ccache`, 20 GB cap). Without ccache
   the scripts configure exactly as before. `CCACHE_DISABLE=1` bypasses it.
3. **Caches ThinLTO backends** (`/lldltocache`, 10 GB cap) and runs them on all
   hardware threads (`/opt:lldltojobs=all`; the default was one per core).
   The dev build links the SDK's ThinLTO bitcode too, so it uses the cache.
4. **Clones glslang from a local mirror.** FetchContent used to clone glslang
   from GitHub into every new build dir (~30 s). `_env.bat` makes a mirror once
   (`%RINKSIDE_CACHE_DIR%\git\glslang.git`) and redirects the URL to it.
5. `_game_ffx_build.bat` **configures only a new build dir** (Ninja reruns CMake
   by itself when a CMake file changes) and works from any directory.

## Numbers (i7-8700K, 12 threads, 2026-11-04)

Wall time including configure. Background CPU load before each run was
3-33% (other agents' single-core work). "Before" is the original scripts
built at the same path, with the same sequence.

| Opt build (`_build_vk_opt.bat`)        | Before | After |
|----------------------------------------|-------:|------:|
| Clean build, cold caches               | 563 s  | 529 s |
| New worktree's first build (warm cache)| 563 s  | 41-48 s |
| One-line src change                    | 186 s  | 18-21 s |
| No-op                                  | 1.6 s  | 2.0 s |

| Dev build (`_game_ffx_build.bat`)      | Before | After |
|----------------------------------------|-------:|------:|
| Clean build, cold caches               | 551 s  | 528 s |
| New worktree's first build (warm cache)| 551 s  | 42 s  |
| One-line src change                    | 13.9 s | 11.6 s |
| No-op                                  | 3.2 s  | 2.1 s |

"Before" for a new worktree is a clean build: nothing was shared. The ThinLTO
link of a clean opt build went from 176 s to 130 s (all 12 threads). A cold
build still compiles all 183 generated files at full cost (~4,000 CPU-s), so it
gains little; the payoff is every build after the first, in any checkout.
In a new worktree about 20-28 s of the ~45 s is CMake configure.

## Output identity

The exe is a function of the source and the build path. Built through the same
path, the new scripts (both caches on, all link threads) and the original
scripts (no caches) give byte-identical opt exes, whichever worktree built
them and whether the objects came from the cache (checked with a per-section
sha256 and a whole-file compare with TimeDateStamp and CheckSum zeroed).
Dev exes differ only in the link timestamp in the debug directory.

**Deviation:** source paths embedded in the exe (`__FILE__` in log and assert
messages, the PDB path) now name the view (`D:/rinkside-view/src/chat.cpp`)
instead of the checkout (`D:/rinkside-wt/<id>/repo/src/chat.cpp`). Code and data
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
  `ccache\`, `thinlto\` and `git\glslang.git`. Clear the caches by deleting the
  folder, or `ccache -d <dir>\ccache -C` for ccache alone. Both caches trim
  themselves to their caps. Stats: `ccache -d <dir>\ccache -s`.
- The glslang mirror is never refreshed. If CMakeLists.txt moves glslang to a
  newer tag, run `git -C <dir>\git\glslang.git fetch` once.
- Cache settings are baked in at configure time: delete the build dir after
  installing or removing ccache.
- glslang's 29 precompiled-header compiles are not cached (ccache needs
  `-fno-pch-timestamp` for them); they cost ~5 s of a new worktree's build.
