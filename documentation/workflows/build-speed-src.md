# Build speed: src/ compile and the dev build

Measured 2026-11-04 on the build PC (i7-8700K, 6 cores / 12 threads), worktree
`bs-src`, branch `exp/build-speed-src`, base `a93e921`. Every multi-core timing ran
under `D:\rinkside-wt\build.lock`; other agents' games and tools were still running.

## Where the time went

`clang -ftime-trace` on single files (opt flags, one core):

| file | total | `nhllegacy_init.h` | other headers | code |
|---|---|---|---|---|
| `shared/gameplay/pro_unlocks.cpp` (100 lines) | 7.2 s | 4.1 s | `rex/hook.h` 2.9 s | ~0 |
| `shared/app/main.cpp` | 12.8 s | 6.6 s | `nhllegacy_app.h` 4.2 s | 1.1 s |
| `online/client/network/online.cpp` | 10.4 s | 4.0 s | ~3 s | 1.4 s |

The frontend was 90-99% of every file. `generated/default/nhllegacy_init.h` is
4 MB: 129,935 `DECLARE_REX_FUNC` lines (260,000 declarations) on top of the SDK and
STL headers, and 29 src files include it. Templates, fmt/spdlog and code generation
were small. `main.cpp` is the only file that includes `nhllegacy_app.h`, so moving
its inline code into a .cpp would not save anything.

## What changed

1. **Precompiled header for the hand-written sources** (`CMakeLists.txt`, last
   block). It holds `nhllegacy_init.h`, the common SDK headers (`rex/logging.h`,
   `hook.h`, `types.h`, `cvar.h`, `runtime.h`, `kernel_state.h`,
   `graphics_system.h`) and 15 STL headers. Generated sources skip it, so their
   compile commands (and compiler-cache keys) are unchanged.
   - 20 sources keep compiling without it (`_nhl_no_pch_regex`), because the PCH
     changed their code: 17 gained a `_Fenv1` constant (UCRT `<fenv.h>`, reached
     through the PCH's headers) they never had, `netplay.cpp` got a different prefetch hint
     (`_MM_HINT_T0` is 3 in clang's `xmmintrin.h` and 1 in `winnt.h`; whichever comes
     last wins), and three got extra `time_get` instantiations and changed functions.
   - `shared/app/pch_fixup.h` is force-included after the PCH. clang (Microsoft ABI) does
     not save in a PCH which copy constructor a thrown class needs, so a throw in an
     inline STL function from the PCH (`_Throw_bad_array_new_length`,
     `std::filesystem`, `std::system_error`, ...) would otherwise copy the exception
     bitwise. One throw of each such class in the fixup header records them again.
     The class list is every type thrown from the PCH's headers (clang
     `-ast-dump`, `CXXThrowExpr`).
   - `<windows.h>` is not in the PCH: putting it first changes `_MM_HINT_T0` for
     files that include xxhash without Windows headers.
2. **Dev build: `-gline-tables-only` for the generated sources** (RelWithDebInfo
   only). Function names and file:line stay in the PDB; locals and types go.

## Numbers

Opt build (`_build_vk_opt.bat` flags, -j12):

| step | before | after |
|---|---|---|
| clean compile of all 70 src objects (wall) | 57.5 s | 30.7 s |
| src compile CPU | ~748 CPU-s | ~302 CPU-s (PCH 14.5 s included) |
| `main.cpp` alone | 11.9 s | 5.9 s |
| `pro_unlocks.cpp` alone | 6.4 s | 0.6 s |
| `online/online.cpp` alone | 9.7 s | 3.6 s |
| `shared/renderer/core/nhl_command_processor.cpp` alone | 12.6 s | 8.5 s |
| one-line src change, compile + ThinLTO link | 12 s + 171 s (link time from the clean build) | 0.6-6 s + 177-187 s (two links in .ninja_log) |
| full clean opt build | 515 s | not re-run (expected ~40 s less) |

The opt one-line change is still the ThinLTO link (the game-build track's area).

Dev build (`_game_ffx_build.bat` configuration, -j12):

| step | before | after |
|---|---|---|
| generated sources, paired sample of 12 files | 359 CPU-s, 26.1 MB obj | 331 CPU-s (-8%), 18.2 MB obj (-30%) |
| full clean build, paired (same worktree, back to back, ninja only) | 527.6 s (generated 6,001 CPU-s, src 994) | 460.5 s (generated 5,604, src 499) |
| `main.cpp` alone | 14.0 s | 7.8 s |
| `pro_unlocks.cpp` alone | 6.4 s | 0.6 s |
| `online/online.cpp` alone | 11.1 s | 5.3 s |
| one-line change in `main.cpp` (ninja: compile + 3.9 s link) | ~18 s | 12.6 s |
| one-line change in a small hook file | ~10 s | 4.6 s |
| no-op (ninja only) | - | 0.06 s |

The dev "one-line change" numbers are ninja alone; `_game_ffx_build.bat` also
re-runs the CMake configure on every call (the game-build track's scripts).

## Verification

- Opt exe: `pecmp.py` against the base build: every section and the whole file
  (TimeDateStamp/CheckSum zeroed) identical, checked twice (after the PCH commit and
  after a later one-file rebuild).
- Per source: `tools/re/pch_irdiff.py` compiles each of the 52 PCH sources to
  pre-link IR with and without the PCH and compares every function and global:
  52/52 identical with the opt flags, and 52/52 with the PGO flags
  (`-fprofile-use` with the profile from the perf worktree; the branch-weight and entry-count metadata
  compared too).
- Dev: `tools/re/pch_irdiff.py` with the dev flags: 52/52 identical. The 12 sampled
  generated objects plus two more have identical code and data sections with `-g`
  and `-gline-tables-only` (only `.debug$*` and `.llvm_addrsig`, the symbol-index
  table, differ). `llvm-symbolizer` on the dev exe maps an address in
  `sub_82A392B0` to `nhllegacy_recomp.51.cpp:35227`.
- Dev exe, both changes against a base build from the same worktree: `.data`,
  `.pdata`, `.reloc`, `.rsrc` and `.tls` identical. `.text` and `.rdata` are not
  byte-identical, and the cause is harmless: in every PCH object the read-only
  constants `_Fenv1` (UCRT) and the `L":AM:am:PM:pm"` literal are emitted in the
  opposite order, so the dev exe lays those two out differently. All 562 differing
  `.text` spots are RIP-relative displacements that moved by exactly that (+2 or -8),
  so the code of all 183 generated files is the same with line tables only;
  the rest of `.rdata` is the PDB path and GUID. PCH objects also gain a
  `/DEFAULTLIB:uuid.lib` directive. ThinLTO hides both, so the opt exe is
  byte-identical.

Not verified: a PGO exe built end to end (the IR check covers the compile step);
the instrumented `_build_vk_pgogen.bat` build; sources behind options that are off
in the scripts (`NHLLEGACY_DET_LOG2`, `NHLLEGACY_IMPORT_TRACE`, the tdb-rx2-ffi
define), which get the PCH unchecked when turned on.

## Maintenance

- After editing the PCH list, delete `CMakeFiles/nhllegacy.dir/cmake_pch.hxx.pch`
  in the build dir. CMake rewrote `cmake_pch.hxx` with an old timestamp here, so
  ninja did not rebuild the PCH and clang stopped with "has been modified since
  the precompiled header was built".
- To check a change to the PCH, `pch_fixup.h` or the no-PCH list, build the PCH
  and run `tools/re/pch_irdiff.py` (usage in the file). A file that differs goes in
  `_nhl_no_pch_regex`, or its cause into `pch_fixup.h`. It ignores the order of
  globals and module-level linker options, so it cannot see the dev layout change
  above; compare objects or the exe for that. The `-fprofile-use` run used a copy
  that also compares `!prof` metadata.
- ccache: a source that uses a PCH is only cached with
  `sloppiness=pch_defines,time_macros` and `-Xclang -fno-pch-timestamp`; without
  them ccache compiles it uncached (ccache 4.13 logs
  `could_not_use_precompiled_header` and runs the compiler). Generated sources do
  not use the PCH.

## Tried or rejected

- PCH for the generated sources: they all start with `#include
  "nhllegacy_init.h"`, so it would save about 4 s each (~730 CPU-s opt, more in
  dev). Not done: it would make them PCH users, which breaks the shared ccache
  across worktrees (the PCH embeds build-dir paths).
- Unity build for src: changes which functions share a ThinLTO module, so the exe
  layout changes.
- glslang from the release archive instead of a git clone: the first configure in
  this worktree spent ~9 min cloning, but the CMake on this PC cannot verify
  GitHub's TLS certificate, and a full `git clone` measured 15 s later, so the
  9 minutes was the network at that time.
