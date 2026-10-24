"""Build a roster pack: the files tools/roster_default.py (rosters, team names)
and tools/ui_patch.py (menus) put in <game>/_mods,
as patches against the player's own game files.

A pack carries only what changed (the roster's records, the team names), not
the game's files: each output file is rebuilt from the original in the
player's _compiled tree with COPY (a range of the original) and DATA (new
bytes) steps. The SHA-256 of the original and of the result are checked on
both ends, so every player who applies a pack ends up with identical files,
and the same roster version online. The launcher applies packs (Install tab).

  python tools/roster_pack.py --game "<...>/NHL Legacy/game" --name "Puck Peak 2026-27" --out rosters.nhlpack

Format (little-endian): "NHLRPAK1", u32 header length, header JSON (utf-8:
name, files[path, source_sha256, target_sha256, target_size]), then per file
its steps: u8 0 = COPY u64 offset u32 length, u8 1 = DATA u32 length bytes,
u8 2 = end of file.
"""
import argparse
import hashlib
import json
import pathlib
import struct

BLOCK = 64


def delta(old, new):
    """[(0, offset, length) | (1, bytes)]: new rebuilt from old."""
    index = {}
    for off in range(0, len(old) - BLOCK + 1, BLOCK):
        index.setdefault(old[off:off + BLOCK], off)
    ops, literal, i, n = [], bytearray(), 0, len(new)
    while i < n:
        off = index.get(new[i:i + BLOCK]) if i + BLOCK <= n else None
        if off is None:
            literal.append(new[i])
            i += 1
            continue
        # Extend the match backwards into the literal run, then forwards.
        back = 0
        while back < len(literal) and off - back > 0 and old[off - back - 1] == literal[-back - 1]:
            back += 1
        if back:
            del literal[-back:]
        if literal:
            ops.append((1, bytes(literal)))
            literal = bytearray()
        start, length = off - back, BLOCK + back
        while i + BLOCK + (length - BLOCK - back) < n and start + length < len(old) and \
                old[start + length] == new[i - back + length]:
            length += 1
        ops.append((0, start, length))
        i = i - back + length
    if literal:
        ops.append((1, bytes(literal)))
    return ops


def apply(old, ops):
    out = bytearray()
    for op in ops:
        out += old[op[1]:op[1] + op[2]] if op[0] == 0 else op[1]
    return bytes(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--game", required=True, help="the game folder (holds _compiled and _mods)")
    ap.add_argument("--name", required=True, help="the pack's name shown in the launcher")
    ap.add_argument("--out", required=True)
    args = ap.parse_args()
    game = pathlib.Path(args.game)
    mods = game / "_mods"
    files, body = [], bytearray()
    # rosterpack.json is what a launcher writes when it applies a pack.
    for target in sorted(p for p in mods.rglob("*") if p.is_file() and p.name != "rosterpack.json"):
        rel = target.relative_to(mods).as_posix()
        old = (game / "_compiled" / rel).read_bytes()
        new = target.read_bytes()
        ops = delta(old, new)
        assert apply(old, ops) == new
        for op in ops:
            if op[0] == 0:
                body += struct.pack("<BQI", 0, op[1], op[2])
            else:
                body += struct.pack("<BI", 1, len(op[1])) + op[1]
        body += b"\x02"
        literal = sum(len(op[1]) for op in ops if op[0] == 1)
        files.append({"path": rel, "source_sha256": hashlib.sha256(old).hexdigest(),
                      "target_sha256": hashlib.sha256(new).hexdigest(), "target_size": len(new)})
        print(f"{rel}: {len(ops)} steps, {literal} new bytes of {len(new)}")
    header = json.dumps({"name": args.name, "files": files}).encode()
    data = b"NHLRPAK1" + struct.pack("<I", len(header)) + header + body
    pathlib.Path(args.out).write_bytes(data)
    print(f"wrote {args.out} ({len(data)} bytes)")


if __name__ == "__main__":
    main()
