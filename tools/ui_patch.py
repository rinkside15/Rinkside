"""Patches to the game's menus (Apt UI scripts inside fe/ion *.big archives),
written to <game>/_mods like the rosters, so tools/roster_pack.py ships them
in the roster pack.

Online Versus: the "Invite Xbox Live Party Member" / "Invite Xbox Live Party"
tile (no Xbox Live parties here; friends are invited from Play a Friend).
matchmakingscreen's script gives its carousel

    numAssets = (_global.PLATFORM == "PS3") ? 3 : 4

and the party tile is the last of the four (quick match, custom, friend, party),
so 3 everywhere drops it, as the PS3 game does. In Apt bytecode:
    ... a2 66 49 12 9d <6> b5 03 99 <4> 02 b5 04 87    ("PS3" Equals Not If, push 3, Jump, push 4, StoreRegister)

The archive entry is RefPack-compressed. When the bytes to change are all
literals in the compressed stream they are changed in place (the archive stays
the same size and nearly every byte the same, which keeps the pack small);
otherwise the entry is stored recompressed (literal runs only).

    python tools/ui_patch.py --game "<...>/NHL Legacy/game"
"""
import argparse
import pathlib
import struct

MATCHMAKING = "fe/ion/online/screens/matchmaking/matchmakingscreen.big"
# push "PS3" (constant 0x66), Equals2, Not, If: then push 3 / push 4 for the tile count.
PS3_TEST = bytes((0xA2, 0x66, 0x49, 0x12, 0x9D))
TILE_COUNTS = bytes((0xB5, 0x03, 0x99, 0, 0, 0, 0, 0x02, 0xB5, 0x04, 0x87))


def refpack_ops(d):
    """The stream as ops: ("lit", bytes) and ("copy", count, distance)."""
    if len(d) < 5 or d[1] != 0xFB:
        raise ValueError("not RefPack")
    size_len = 4 if d[0] & 0x80 else 3
    pos = 2 + size_len * (2 if d[0] & 0x01 else 1)
    ops = []
    while pos < len(d):
        b0 = d[pos]
        if b0 < 0x80:
            b1 = d[pos + 1]
            lit, cnt, off, pos = b0 & 3, ((b0 >> 2) & 7) + 3, ((b0 & 0x60) << 3) + b1 + 1, pos + 2
        elif b0 < 0xC0:
            b1, b2 = d[pos + 1], d[pos + 2]
            lit, cnt, off, pos = b1 >> 6, (b0 & 0x3F) + 4, ((b1 & 0x3F) << 8) + b2 + 1, pos + 3
        elif b0 < 0xE0:
            b1, b2, b3 = d[pos + 1], d[pos + 2], d[pos + 3]
            lit, cnt, off, pos = (b0 & 3, ((b0 & 0x0C) << 6) + b3 + 5,
                                  ((b0 & 0x10) << 12) + (b1 << 8) + b2 + 1, pos + 4)
        elif b0 < 0xFC:
            n = ((b0 & 0x1F) << 2) + 4
            ops.append(("lit", d[pos + 1:pos + 1 + n]))
            pos += 1 + n
            continue
        else:
            ops.append(("lit", d[pos + 1:pos + 1 + (b0 & 3)]))
            break
        if lit:
            ops.append(("lit", d[pos:pos + lit]))
        pos += lit
        ops.append(("copy", cnt, off))
    return ops


def refpack_build(ops, size):
    """RefPack stream of ops (literal runs merged and split as the format needs)."""
    out = bytearray(b"\x10\xfb" + size.to_bytes(3, "big"))
    pending = bytearray()

    def flush_runs():
        nonlocal pending
        while len(pending) >= 4:
            n = min(112, len(pending) & ~3)
            out.append(0xE0 | ((n - 4) >> 2))
            out.extend(pending[:n])
            del pending[:n]

    for op in ops:
        if op[0] == "lit":
            pending += op[1]
            continue
        flush_runs()
        lit, (cnt, off) = len(pending), op[1:]
        o = off - 1
        if cnt <= 10 and off <= 1024:
            out += bytes((((o >> 3) & 0x60) | ((cnt - 3) << 2) | lit, o & 0xFF))
        elif 4 <= cnt <= 67 and off <= 16384:
            out += bytes((0x80 | (cnt - 4), (lit << 6) | (o >> 8), o & 0xFF))
        else:
            c = cnt - 5
            out += bytes((0xC0 | ((o >> 12) & 0x10) | ((c >> 6) & 0x0C) | lit, (o >> 8) & 0xFF, o & 0xFF, c & 0xFF))
        out += pending
        pending = bytearray()
    flush_runs()
    out.append(0xFC | len(pending))
    out += pending
    return bytes(out)


def refpack_decode(d):
    """(output, source): source[i] is the stream offset of output byte i when it was a
    literal, else -1."""
    if len(d) < 5 or d[1] != 0xFB:
        raise ValueError("not RefPack")
    size_len = 4 if d[0] & 0x80 else 3
    out_len = int.from_bytes(d[2:2 + size_len], "big")
    pos = 2 + size_len * (2 if d[0] & 0x01 else 1)
    out, src = bytearray(), []

    def literal(n):
        nonlocal pos
        out.extend(d[pos:pos + n])
        src.extend(range(pos, pos + n))
        pos += n

    while pos < len(d):
        b0 = d[pos]
        if b0 < 0x80:
            b1 = d[pos + 1]
            pos += 2
            literal(b0 & 3)
            cnt, off = ((b0 >> 2) & 7) + 3, ((b0 & 0x60) << 3) + b1 + 1
        elif b0 < 0xC0:
            b1, b2 = d[pos + 1], d[pos + 2]
            pos += 3
            literal(b1 >> 6)
            cnt, off = (b0 & 0x3F) + 4, ((b1 & 0x3F) << 8) + b2 + 1
        elif b0 < 0xE0:
            b1, b2, b3 = d[pos + 1], d[pos + 2], d[pos + 3]
            pos += 4
            literal(b0 & 3)
            cnt, off = ((b0 & 0x0C) << 6) + b3 + 5, ((b0 & 0x10) << 12) + (b1 << 8) + b2 + 1
        elif b0 < 0xFC:
            pos += 1
            literal(((b0 & 0x1F) << 2) + 4)
            continue
        else:
            pos += 1
            literal(b0 & 3)
            break
        start = len(out) - off
        for i in range(cnt):
            out.append(out[start + i])
            src.append(-1)
    return bytes(out[:out_len]), src[:out_len]


def refpack_encode(data):
    """RefPack with literal runs only (valid, just not smaller)."""
    out = bytearray(b"\x10\xfb" + len(data).to_bytes(3, "big"))
    pos = 0
    while len(data) - pos >= 4:
        n = min(112, (len(data) - pos) & ~3)
        out.append(0xE0 | ((n - 4) >> 2))
        out += data[pos:pos + n]
        pos += n
    out.append(0xFC | (len(data) - pos))
    out += data[pos:]
    return bytes(out)


def big_entries(raw):
    """[(name, offset, size)] of a BIGF archive."""
    if raw[:4] != b"BIGF":
        raise ValueError("not a BIGF archive")
    count = struct.unpack_from(">I", raw, 8)[0]
    pos, out = 16, []
    for _ in range(count):
        off, size = struct.unpack_from(">II", raw, pos)
        end = raw.index(b"\0", pos + 8)
        out.append((raw[pos + 8:end].decode(), off, size))
        pos = end + 1
    return out


def big_replace(raw, name, blob):
    """The archive with one entry's data replaced (later entries move, laid out as the game's are)."""
    entries = big_entries(raw)
    header_end = entries[0][1]
    out = bytearray(raw[:header_end])
    pos, table = 16, []
    for n, off, size in entries:
        data = blob if n == name else raw[off:off + size]
        if n != entries[0][0]:  # the game's archives: entries on the next 64-byte boundary
            out += bytes((len(out) // 64 + 1) * 64 - len(out))
        struct.pack_into(">II", out, pos, len(out), len(data))
        pos = out.index(b"\0", pos + 8) + 1
        out += data
    struct.pack_into("<I", out, 4, len(out))
    return bytes(out)


def drop_party_tile(script):
    """The script with the carousel's tile count 3 on every platform (count of changes)."""
    at = script.find(PS3_TEST)
    tiles = script.find(TILE_COUNTS, at, at + 32) if at >= 0 else -1
    if tiles < 0:
        return script, 0
    out = bytearray(script)
    out[tiles + 9] = 3
    return bytes(out), 1


def patch_matchmaking(raw):
    name, off, size = next(e for e in big_entries(raw) if e[0] == "0")
    stream = raw[off:off + size]
    script, source = refpack_decode(stream)
    patched, count = drop_party_tile(script)
    if not count:
        raise ValueError("the carousel's tile count was not found (unexpected game version?)")
    changed = [i for i in range(len(script)) if script[i] != patched[i]]
    if all(source[i] >= 0 for i in changed):
        stream2 = bytearray(stream)
        for i in changed:
            stream2[source[i]] = patched[i]
        if refpack_decode(bytes(stream2))[0] == patched:
            out = bytearray(raw)
            out[off:off + size] = stream2
            return bytes(out), count, "in place"
    # Keep the stream, but write the copies that produce changed bytes (or copy
    # from them) as literals instead, until it decodes to the patched script.
    ops = refpack_ops(stream)
    literal = set()
    for _ in range(100):
        rebuilt, at = [], 0
        for k, op in enumerate(ops):
            n = len(op[1]) if op[0] == "lit" else op[1]
            rebuilt.append(("lit", patched[at:at + n]) if op[0] == "lit" or k in literal else op)
            at += n
        blob = refpack_build(rebuilt, len(patched))
        got = refpack_decode(blob)[0]
        if got == patched:
            return big_replace(raw, name, blob), count, f"{len(literal)} copies rewritten"
        bad = next(i for i in range(len(patched)) if got[i] != patched[i])
        at = 0
        for k, op in enumerate(ops):
            n = len(op[1]) if op[0] == "lit" else op[1]
            if at <= bad < at + n:
                literal.add(k)
                break
            at += n
    return big_replace(raw, name, refpack_encode(patched)), count, "recompressed"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--game", required=True, help="the game folder (holds _compiled and _mods)")
    args = ap.parse_args()
    game = pathlib.Path(args.game)
    raw = (game / "_compiled" / MATCHMAKING).read_bytes()
    out, count, how = patch_matchmaking(raw)
    target = game / "_mods" / MATCHMAKING
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(out)
    print(f"{MATCHMAKING}: Online Versus without the Xbox Live Party tile ({how}) -> {target}")


if __name__ == "__main__":
    main()
