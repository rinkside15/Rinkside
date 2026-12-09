"""Map guest addresses to the recompiled function containing them, plus callers.

    python tools/re/func_at.py 0x830ABC74 0x827F200C

For each address prints the containing sub_XXXXXXXX (the nearest function start
at or below it), its generated file, and every function that calls it directly.
"""
import bisect
import collections
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2] / "generated" / "default"
FUNC_RE = re.compile(r"^DEFINE_REX_FUNC\(sub_([0-9A-F]{8})\)", re.M)
CALL_RE = re.compile(r"^\s*sub_([0-9A-F]{8})\(ctx, base\);", re.M)


def index():
    starts = {}
    callers = collections.defaultdict(set)
    for path in sorted(ROOT.glob("nhllegacy_recomp.*.cpp")):
        text = path.read_text(errors="replace")
        funcs = [(m.start(), int(m.group(1), 16)) for m in FUNC_RE.finditer(text)]
        for _, addr in funcs:
            starts[addr] = path.name
        positions = [p for p, _ in funcs]
        for m in CALL_RE.finditer(text):
            i = bisect.bisect_right(positions, m.start()) - 1
            if i >= 0:
                callers[int(m.group(1), 16)].add(funcs[i][1])
    return starts, callers


def main():
    starts, callers = index()
    ordered = sorted(starts)
    for arg in sys.argv[1:]:
        a = int(arg, 16)
        i = bisect.bisect_right(ordered, a) - 1
        f = ordered[i]
        cs = ", ".join(f"sub_{c:08X}" for c in sorted(callers.get(f, ())) if c != f) or "(none direct)"
        print(f"0x{a:08X} -> sub_{f:08X} (+0x{a - f:X}) in {starts[f]}\n    callers: {cs}")


if __name__ == "__main__":
    main()
