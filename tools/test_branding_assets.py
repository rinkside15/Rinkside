"""Read-only integration checks for Rinkside's generated branding overlays.

Run after launching the game once, with --game-root and --cache-root pointing
at that launch's extracted game directory and cache root (not cache/guest).
"""
import argparse
import struct
from pathlib import Path
from frontend_asset_probe import unpack


def entries(path):
    data = path.read_bytes()
    assert data[:4] == b"BIGF", path
    count, end = struct.unpack_from(">II", data, 8)
    assert 0 < count <= 64 and 16 <= end <= len(data), path
    out = {}
    pos = 16
    for _ in range(count):
        offset, size = struct.unpack_from(">II", data, pos)
        pos += 8
        stop = data.index(0, pos, end)
        key = data[pos:stop].decode("ascii")
        pos = stop + 1
        assert offset <= len(data) and size <= len(data) - offset, key
        out[key] = data[offset:offset + size]
    return out


def linear_bc3(texture, height):
    assert texture[:4] == b"XPR2" and texture[79] == 0x54
    assert len(texture) == 96 + 512 * height
    assert struct.unpack_from(">I", texture, 80)[0] == ((height - 1) << 13 | 511)
    result = bytearray(512 * height)
    for y in range(height // 4):
        for x in range(128):
            macro = ((x >> 5) + (y >> 5) * 4) << 11
            micro = ((x & 7) + ((y & 14) << 2)) << 4
            o = macro + ((micro & ~15) << 1) + (micro & 15) + ((y & 1) << 4)
            offset = ((o & ~511) << 3) + ((y & 16) << 7) + ((o & 448) << 2) + (((((y & 8) >> 2) + (x >> 3)) & 3) << 6) + (o & 63)
            block = texture[96 + offset:112 + offset]
            block = b"".join(block[i:i + 2][::-1] for i in range(0, 16, 2))
            start = (y * 128 + x) * 16
            result[start:start + 16] = block
    return result


def check(game, cache):
    resources = Path(__file__).resolve().parents[1] / "resources" / "branding"
    specs = [
        ("fe/ion/game/screens/bootflow/03_pressstart.big", "4", 512, "title.bc3", {"1", "4"}),
        ("fe/ion/artassets/pressstart/pressstartlogo.big", "2", 256, "secondary.bc3", {"2"}),
    ]
    for relative, key, height, resource, changed in specs:
        original = entries(game / "_compiled" / relative)
        overlay = entries(cache / "guest" / relative)
        assert original.keys() == overlay.keys()
        for name in original.keys() - changed:
            assert original[name] == overlay[name], (relative, name)
        assert linear_bc3(unpack(overlay[key]), height) == (resources / resource).read_bytes()
        if "1" in changed:
            constants = unpack(overlay["1"])
            assert b"txtCopyright\0" in constants and b"TitleScreen_Copyright\0" not in constants
        print("PASS:", relative, "texture and untouched UI entries")

    relative = "fe/ion/game/pods/helpers/generalhelpers.big"
    original = entries(game / "_compiled" / relative)
    overlay = entries(cache / "guest" / relative)
    assert original.keys() == overlay.keys()
    for name in original.keys() - {"1"}:
        assert original[name] == overlay[name], (relative, name)
    before, after = unpack(original["1"]), unpack(overlay["1"])
    assert before.replace(b"BOOTFLOW_MOVIES\0", b"BOOTFLOW_MOVIEX\0") == after
    assert b"BOOTFLOW_MOVIES\0" not in after and b"EAlogo.vp6\0" in after
    print("PASS:", relative, "EA intro movie unbound, everything else untouched")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game-root", required=True, type=Path)
    parser.add_argument("--cache-root", required=True, type=Path)
    args = parser.parse_args()
    check(args.game_root, args.cache_root)

