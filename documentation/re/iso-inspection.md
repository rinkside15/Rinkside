# NHL Legacy disc inspection (November 26, 2026)

The supplied `NHL Legacy Edition (USA, Europe) (En,Fr,De,Sv,Fi,Ru,Cs).iso`
was read directly, without mounting, modifying or executing it. This page adds a
disc identity and file map, plus a focused Ghidra study of language selection.
The study uses the existing runtime dump; it is **not** a verified decompilation
of the unmodified executable on this ISO.

## Evidence and identity

| Evidence | Scope |
|---|---|
| [ISO inventory](evidence/iso-inventory-2026-11-26.json) | Full-image SHA-256, all 171 file paths with absolute byte offsets and lengths, XEX header metadata |
| [Ghidra report](evidence/language-ghidra-2026-11-26.txt) | Addressed assembly and pseudocode for seven functions in the existing guest dump |
| [Earlier source comparison](../online/desync-investigation-2026-11-25.md) | Executable match and earlier sync-ring study; search for “Ghidra 12.1.4” |

The source was the named ISO inside the same-named directory under
`C:\Users\vezin\Downloads`. The filename's region/language labels are supplied
labels, not evidence that each named localization has been decoded or tested.

| Property | Observed value |
|---|---|
| ISO size | 8,738,846,720 bytes |
| ISO SHA-256 | `f1a34862ab5c630af461e04c53b4878e4b4a205cefedbad99c8ce112a46afa1a` |
| Game partition base | `0x02080000` (34,078,720 bytes) |
| XDVDFS volume descriptor | 34,144,256 bytes; `MICROSOFT*XBOX*MEDIA` |
| Sector size | 2,048 bytes |
| Root directory | Partition-relative sector 2,116,879; 2,048 bytes |
| File payload total | 6,450,973,987 bytes (excludes directories and image padding/other areas) |
| Directories | 3: `$SystemUpdate`, `gamedata`, `gamedata/anim` |
| `default.xex` | Absolute ISO offset 4,358,998,016; length 10,448,896 bytes |
| XEX SHA-256 | `d818eb15775c1fee34b057b0fc494b211535d07123230ee45bd7d40991c55624` |
| XEX execution ID | Title `454109EC`, media `3CF2A23F`, version/base version `00000004`, disc 1 of 1 |
| XEX header | `XEX2`; module flags `0x1`; PE payload offset `0x5000`; security-info offset `0xA0` |
| Entry point / image base | Optional headers `0x10100` = `0x82899A80`, `0x10201` = `0x82000000` |

The locally installed `out/build/win-amd64-vk-ffx/game/default.xex` was hashed
again and matches this ISO's executable. This does not establish that installed
assets or the existing decompressed dump are unmodified. Header values are
declarations; disc authentication and executable signatures were not verified.

## Where the disc stores things

The top-level inventory contains 17 `.big`, 26 `.xex`, 115 `.xzp`, four `.lex`,
one `.manifest`, one `.xtt`, one `.viv` and six files without extensions.
151 of the 171 files are under `$SystemUpdate/`; the other 20 are the game
files below. In particular, the 25 extra `.xex` files are update components,
not evidence of 25 additional NHL game executables.

| Game file | Bytes |
|---|---:|
| `default.xex` | 10,448,896 |
| `boot.big` | 11,184,432 |
| `audioboot.big` / `audioboot2.big` | 1,381,808 / 5,635,728 |
| `renderboot.big` | 9,401,248 |
| `cacheboot.big` | 31,705,408 |
| `cache.big` | 312,439,568 |
| `cacheaudio.big` | 79,725,376 |
| `cachemovie.big` | 11,086,736 |
| `cacheoverlay.big` | 3,487,968 |
| `cacherender.big` | 1,458,552,880 |
| `nocache.big` | 2,301,830,880 |
| `nocacherender.big` | 1,938,855,744 |
| `data0.big` | 29,427,680 |
| `gamedata/aidata.big` | 1,504 |
| `gamedata/gps.big` | 2,487 |
| `gamedata/nis.big` | 79,504,208 |
| `gamedata/anim/faceposer.big` | 8,050,064 |
| `options.viv` / `nxeart` | 284 / 462,848 |

These are observed filenames and sizes. Their names suggest audio, rendering,
movies and AI, but this pass does not decode their payloads. Nested resources
such as `fe/loc/nhl_*.db` are not loose files in this XDVDFS inventory; start with
[UI scripts and assets](ui-scripts-and-assets.md) for BIG/RefPack tooling and
the existing asset lookup workflow. The JSON gives exact ISO ranges for
targeted archive extraction without unpacking the entire disc.

## What Ghidra adds: language selection

Ghidra 12.1.4 imported the existing 32,112,640-byte
`out/build/win-amd64-vk-ffx/guest_image_dump.bin` as a raw binary at `0x82000000`,
using `PowerPC:BE:64:64-32addr`, with automatic analysis disabled. Its SHA-256 is
`5e243f948e4013956baf75245bcdc9c7265f287072a96db01ab4e67a486ab02c`.
These are static observations of that dump. Generic PowerPC ABI recovery does
not model Xbox register-save helpers; check register operations and branch
addresses in the report before treating inferred C types as signatures.

| Function | Assembly-backed observation |
|---|---|
| `sub_826F2EC8` | Loads the service pointer from **`0x83D9431C`**, calls vtable offset `0x18`, and accepts exactly low-byte value 1. Returns the APT true object at `0x83D93718` or false object at `0x83D93714`. |
| `sub_826F53D0` | Reads the top APT argument via `0x83D953D8`/`0x83D953E0`, converts it with `sub_8247AE78`, and passes it in r4 to the service at **`0x83D9447C`**, vtable offset `0x34`; then calls `sub_826EAE78`. |
| `sub_8299F578` | Uses an **unsigned** r4 comparison against 8 before calling `sub_82941880` and `sub_82967FA0`. ID 4 has an additional conditional path via `sub_82985C20` and `sub_829FA388`. Its purpose is not established here. |
| `sub_82967FA0` | Compares the requested value with `0x839B3960`; unchanged values return early. On change it clamps signed values outside 0..8 to 0, stores the result, and for values other than 8 calls `sub_82941890`, clears receiver +8, then calls `sub_82967D18`. |
| `sub_82AAD2C8` | Calls `sub_82E54710`; returns 1 when it is false, otherwise returns `sub_82985C20`'s result. |
| `sub_82E54710` | Returns whether the word at `0x83A5701C` equals 1. This pass does not identify its writer. |
| `sub_82E54558` | Lazily initializes cached word `0x83A57014` when it is `0xFFFFFFFF`; extracts bits 8..15 of the result from `0x8398CA0C`, caches 0 for byte 0 or `0x7F` and 1 otherwise, then tests for 1. The import's name is not resolved in this raw import. |

This refines the existing `src/language.cpp` comments: the picker and setter
read **different service globals**. Also, the inspected picker helper does not
directly call `sub_82E54558`; its observed branch goes through `sub_82E54710`
and an unresolved `sub_82985C20` call. A region-only explanation of picker
visibility therefore needs further tracing. No language hook was changed.

The setter's eight-value public range and the lower-level routine's special
value 8 must not be combined into a claim that nine selectable languages exist.
Mapping IDs to localization filenames, explaining ID 4's extra path, resolving
vtable targets from an unmodified image, and establishing the writer of
`0x83A5701C` remain open. There was no language-switch runtime test.

## Repeat the inspection

From the repository root, using Python 3.10+:

```powershell
$Iso = 'C:\Users\vezin\Downloads\NHL Legacy Edition (USA, Europe) (En,Fr,De,Sv,Fi,Ru,Cs)\NHL Legacy Edition (USA, Europe) (En,Fr,De,Sv,Fi,Ru,Cs).iso'
py -3 tools/inspect_disc.py $Iso --out out/iso-repeat/inventory.json
```

The script uses read-only I/O, validates directory bounds/cycles and hashes the
entire ISO in chunks. The inventory is deterministic for the same image. It
does not individually hash every file or decode BIG archives. Keep the image
unchanged while inspection runs. The script follows the partition candidates
and directory layout in `tools/rinkside-rs/crates/builder/src/xdvdfs.rs`.

Set `$GhidraHome` to the installed Ghidra directory and `$env:JAVA_HOME` to a
compatible JDK 21 directory. Use a fresh output directory/project:

```powershell
$ResearchOut = "$pwd/out/iso-language-repeat"
New-Item -ItemType Directory -Force $ResearchOut | Out-Null
& "$GhidraHome/support/analyzeHeadless.bat" $ResearchOut DiscLanguage `
  -import "$pwd/out/build/win-amd64-vk-ffx/guest_image_dump.bin" `
  -loader BinaryLoader -loader-baseAddr 0x82000000 `
  -processor PowerPC:BE:64:64-32addr -noanalysis `
  -scriptPath "$pwd/tools/ghidra" `
  -postScript ResearchDiscLanguage.java "$ResearchOut/language-research.txt"
```

For the same existing project use `-process guest_image_dump.bin` instead of
the import/loader/processor arguments. Do not feed the ISO or compressed XEX
to the raw-binary loader and interpret the result as guest code. To strengthen
provenance, a future pass should extract and decompress this ISO's verified
XEX and compare its code ranges with the dump before making vanilla-code claims.

## Verification

The real ISO inventory completed, all seven Ghidra functions decompiled, and
the native `nhllegacy` target rebuilt and linked successfully (exit 0).
Repeating the full ISO walk and hash produced byte-for-byte identical JSON;
`out/iso-research-20261126/inventory-comparison.txt` records the comparison.
Existing compiler deprecation warnings remain. Local build and headless logs
are in `out/iso-research-20261126/`; the portable inventory and addressed
Ghidra report are retained above. No simulation or game behavior was changed.

Craft Anything `rebuild_check` was also requested with a one-minute wait. It
returned `slow/timed_out` and instructed the builder not to retry; its result
is **unverified**, separate from the successful native build. The tool says
its build check continues after the turn.
