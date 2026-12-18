"""Diff host/guest netplay page-hash dumps (NHL_NETPLAY_DUMP=1).

Usage: python tools/re/netplay_page_diff.py <run_root> [frame ...]
       python tools/re/netplay_page_diff.py --raw <run_root> <range_start_hex> <frame>
  run_root = dir holding host/ and guest/ (tools/e2e/netplay_local.ps1 uses
  out/netplay-local). Without frames, diffs every frame both sides dumped.

Prints, per frame, how many 64 KiB pages differ, grouped by 16 MiB region, and
which pages differ at EVERY compared frame (persistent divergence) vs only some
(likely transient buffers).
"""
import collections
import pathlib
import re
import sys


def load(path):
    pages = {}
    for line in path.read_text().splitlines():
        addr, h = line.split()
        pages[int(addr, 16)] = h
    return pages


def raw_diff(root, base, frame):
    """Byte-level diff of netplay_raw_<frame>_{host,guest}.bin (NHL_NETPLAY_RAW
    with a single range starting at `base`). Prints differing 32-bit words."""
    a = (root / "host" / f"netplay_raw_{frame:06d}_host.bin").read_bytes()
    b = (root / "guest" / f"netplay_raw_{frame:06d}_guest.bin").read_bytes()
    words = [i for i in range(0, min(len(a), len(b)) - 3, 4) if a[i:i + 4] != b[i:i + 4]]
    print(f"frame {frame}: {len(words)} differing words in {len(a)} bytes")
    for i in words[:400]:
        print(f"    0x{base + i:08X}: host={a[i:i + 4].hex()} guest={b[i:i + 4].hex()}")


def main():
    if len(sys.argv) >= 5 and sys.argv[1] == "--raw":
        raw_diff(pathlib.Path(sys.argv[2]), int(sys.argv[3], 16), int(sys.argv[4]))
        return
    root = pathlib.Path(sys.argv[1])
    want = set(int(f) for f in sys.argv[2:])
    frames = []
    for p in sorted((root / "host").glob("netplay_pages_*_host.txt")):
        f = int(re.search(r"_(\d+)_host", p.name).group(1))
        g = root / "guest" / f"netplay_pages_{f:06d}_guest.txt"
        if g.exists() and (not want or f in want):
            frames.append((f, p, g))
    if not frames:
        print("no matching dump pairs")
        return
    seen = collections.Counter()
    for f, hp, gp in frames:
        a, b = load(hp), load(gp)
        common = a.keys() & b.keys()
        diff = sorted(k for k in common if a[k] != b[k])
        seen.update(diff)
        regions = collections.Counter(k >> 24 for k in diff)
        print(f"frame {f:6d}: pages host={len(a)} guest={len(b)} common={len(common)} "
              f"differ={len(diff)} only_host={len(a.keys() - b.keys())} "
              f"only_guest={len(b.keys() - a.keys())}")
        for r, n in sorted(regions.items()):
            print(f"    0x{r:02X}000000-0x{r:02X}FFFFFF: {n} pages")
    always = sorted(k for k, n in seen.items() if n == len(frames))
    print(f"\n{len(seen)} distinct pages ever differed; {len(always)} differ at all "
          f"{len(frames)} frames")
    for k in always[:40]:
        print(f"    always: 0x{k:08X}")


if __name__ == "__main__":
    main()
