"""Find recompiled functions that reference given guest global addresses.

    python tools/find_global_refs.py 0x839ACC38 0x83B3A88C ...

Scans generated/default/*.cpp for the PPC idiom `lis rX,HI` followed (in the
same function) by a use of rX with displacement LO, where (HI << 16) + LO is
the address (LO is a signed 16-bit offset, so HI is rounded). Matches within
+-0x40 of an address are reported too (struct fields near the target). Prints
each function with the instruction line(s) that touch the address and whether
they load or store.
"""
import collections
import pathlib
import re
import sys

FUNC_RE = re.compile(r"^(?:DEFINE_REX_FUNC|PPC_FUNC_IMPL)\((?:__imp__)?(\w+)\)")
LIS_RE = re.compile(r"//\s*lis\s+r(\d+),(-?\d+)")
USE_RE = re.compile(r"//\s*(\w+)\s+(?:r|f|v)\d+,(-?\d+)\(r(\d+)\)|//\s*(addi)\s+r\d+,r(\d+),(-?\d+)")
WINDOW = 0x40


def split(addr):
    hi = ((addr + 0x8000) >> 16) & 0xFFFF
    hi = hi - 0x10000 if hi >= 0x8000 else hi
    return hi


def main():
    targets = [int(a, 16) for a in sys.argv[1:]]
    root = pathlib.Path(__file__).resolve().parent.parent / "generated" / "default"
    hits = collections.defaultdict(list)
    for path in sorted(root.glob("*.cpp")):
        func = None
        lis = {}
        for line in path.read_text(errors="replace").splitlines():
            m = FUNC_RE.match(line)
            if m:
                func, lis = m.group(1), {}
                continue
            m = LIS_RE.search(line)
            if m:
                lis[int(m.group(1))] = int(m.group(2))
                continue
            m = USE_RE.search(line)
            if not m or func is None:
                continue
            if m.group(1):
                op, disp, reg = m.group(1), int(m.group(2)), int(m.group(3))
            else:
                op, reg, disp = m.group(4), int(m.group(5)), int(m.group(6))
            if reg not in lis:
                continue
            ea = ((lis[reg] << 16) + disp) & 0xFFFFFFFF
            for t in targets:
                if abs(ea - t) <= WINDOW:
                    kind = "store" if op.startswith("st") else "addr" if op == "addi" else "load"
                    hits[t].append((func, kind, ea, line.strip()[3:], path.name))
    for t in targets:
        print(f"0x{t:08X}:")
        seen = set()
        for func, kind, ea, text, fname in hits[t]:
            key = (func, kind, ea)
            if key in seen:
                continue
            seen.add(key)
            off = f"{ea - t:+#x}" if ea != t else "exact"
            print(f"    {func:16s} {kind:5s} {off:7s} {text:32s} {fname}")
        if not hits[t]:
            print("    (no direct lis/disp references)")


if __name__ == "__main__":
    main()
