# Faster codegen (tools/sdk/rexglue-codegen-parallel.patch)

`rexglue codegen` for NHL Legacy took 18-39 minutes. Almost all of that time was
two all-pairs scans in the analysis, not code emission or file writing. The
patch removes both scans. The output is byte-identical.

The patch name is older than the fix. Nothing in it runs in parallel: once the
scans were gone the whole run took about 22 s, so threads were not needed.

## What changed

1. `FunctionGraph::notifyFunctionAdded` (src/codegen/function_graph.cpp).
   Every `addFunction` call (PDATA registration, discovery, GapFill) visited
   every pending function so it could resolve jumps to the new address. That is
   O(F^2) with F around 130,000 functions. The graph now keeps an index from jump target
   to the functions that recorded an unresolved jump to it, and visits only
   those. `tryResolveAgainst` changes only the node it is called on, so the
   order of visits never mattered. The index is filled at the one place
   unresolved jumps are added (`addUnresolvedJumpToFunction`). Stale entries for
   replaced or removed functions are looked up again and skipped, or are
   harmless no-ops.
2. `cleanupAbsorbedGapFills` (src/codegen/phase_gapfill.cpp). This checked every
   GAP_FILL against every function. `containsAddress(a)` needs `base <= a`, so
   any function that contains a GAP_FILL's entry has a lower base. Both of the
   old removal rules ("absorbed by a higher authority" and "a lower GAP_FILL
   survives") therefore reduce to "some lower-based function contains it". The
   new code sorts functions by base and walks back only while a prefix maximum
   of `base + size` still reaches the address. `containsAddress` still makes the
   final decision, so the removal set does not change.
3. `CodegenWriter::write` (src/codegen/codegen_writer.cpp). This is not a
   speed fix for codegen itself; it saves build time afterwards. The writer
   deleted every old generated file before `FlushPendingWrites`, so that
   function's "skip if the content is unchanged" check never matched. Every run
   rewrote all 185 files with new timestamps, which forced a full rebuild of the
   generated code (about 3,700 CPU-s). Old files are now removed only after
   writing, and only if this run did not write them again. The deleted and
   written file lists that the stale-include report uses are unchanged.

## Measurements (i7-8700K, same session)

| run | wall | CPU | peak working set |
|---|---|---|---|
| original, 1 core, BelowNormal, builds running | 2,616 s | 963 s | 1.09 GB |
| patched, 1 core, BelowNormal, builds running | 153 s | 24 s | 1.09 GB |
| patched, 1 core, BelowNormal, PC near idle | 22-30 s | 22-25 s | 1.09 GB |

CPU time is the fair comparison, because the wall times depend on how much
other work the PC was running: 963 s became about 23 s (about 40x). An earlier
run of the original on one core had about 1,094 s of active wall time.

Patched phase split (1 core): Register 1 s, Scan 0.3 s, Discover 3 s, GapFill
2 s, Write 15.6 s. Emitting and writing the code is now most of the run.
Running emission in parallel could save about 12 s more, but it was skipped:
it is not worth the thread-safety risk.

## Verification

- The patched tool's output tree was compared byte for byte with the original
  tool's output (`scratch\base`) and with `D:\rinkside\generated\default`:
  identical, 185 files, across four separate runs (deterministic).
- A rerun into an existing output folder changed 0 of 185 file timestamps.
- A planted stale `nhllegacy_recomp.999.cpp` was removed, and a hand-edited
  generated file was restored to the original bytes.
- `git apply --check` succeeds against the shared SDK's patched working tree.

## Reproduce

```
rexglue.exe codegen nhllegacy_manifest.toml   # in a scratch copy of the manifest folder
diff -rq <scratch>/generated D:/rinkside/generated
```
