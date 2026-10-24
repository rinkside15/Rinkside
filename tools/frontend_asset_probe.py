"""Read-only BIGF/RefPack symbol probe for the in-game favourite-team tile.

No guest code is patched. Requires the user's extracted assets, not the ISO.
Writes a small JSON symbol report, never extracted game binaries.
"""
import argparse
import json
import re
import struct
from pathlib import Path

def unpack(data):
    """Decode the 0x10FB RefPack variant used by the inspected ION assets."""
    if data[:2] != b"\x10\xfb":
        return data
    if len(data) < 5:
        raise ValueError("Truncated RefPack header")
    expected = int.from_bytes(data[2:5], "big")
    if expected >= 32 * 1024 * 1024:
        raise ValueError("RefPack output too large")
    output = bytearray()
    cursor = 5
    terminated = False
    while cursor < len(data):
        command = data[cursor]
        cursor += 1
        count = offset = 0
        extra = 3 if 0xC0 <= command < 0xE0 else 2 if 0x80 <= command < 0xC0 else 1 if command < 0x80 else 0
        if cursor + extra > len(data):
            raise ValueError("Truncated RefPack command")
        if command >= 0xFC:
            literals = command & 3
            terminated = True
        elif command >= 0xE0:
            literals = ((command & 31) << 2) + 4
        elif command >= 0xC0:
            b1, b2, b3 = data[cursor:cursor + 3]
            literals = command & 3
            count = ((command & 12) << 6) + b3 + 5
            offset = ((command & 16) << 12) + (b1 << 8) + b2 + 1
        elif command >= 0x80:
            b1, b2 = data[cursor:cursor + 2]
            literals = b1 >> 6
            count = (command & 63) + 4
            offset = ((b1 & 63) << 8) + b2 + 1
        else:
            b1 = data[cursor]
            literals = command & 3
            count = ((command & 28) >> 2) + 3
            offset = ((command & 96) << 3) + b1 + 1
        cursor += extra
        if cursor + literals > len(data):
            raise ValueError("Truncated RefPack literals")
        output.extend(data[cursor:cursor + literals])
        cursor += literals
        if count:
            if offset > len(output):
                raise ValueError("Invalid RefPack back-reference")
            for _ in range(count):
                output.append(output[-offset])
        if len(output) > expected:
            raise ValueError("RefPack exceeds declared length")
        if terminated:
            break
    if not terminated or len(output) != expected:
        raise ValueError("RefPack length mismatch or missing terminator")
    return bytes(output)

ASSETS = [
    "game/background/nhlmainmenubackground.big",
    "game/components/nhlbackgroundmovieplayer.big",
    "game/screens/misc/selectfavouriteteamscreen.big",
]
SYMBOLS = re.compile(r"Favourite|Favorite|Schedule|matchupDate|HOME_TEAM_ID|AWAY_TEAM_ID|mcDate|NHLBackgroundMoviePlayer|ION_GameSetup|_ShowHomeVsAwayMatchup", re.I)

def inspect(path):
    if path.stat().st_size > 32 * 1024 * 1024:
        raise ValueError("Archive exceeds diagnostic size limit")
    data = path.read_bytes()
    if len(data) < 16 or data[:4] not in (b"BIGF", b"BIG4"):
        raise ValueError("Expected BIGF/BIG4 archive")
    count, directory_end = struct.unpack_from(">II", data, 8)
    if count > 10000 or directory_end > len(data):
        raise ValueError("Invalid archive directory")
    cursor = 16
    result = []
    for index in range(count):
        if cursor + 8 > directory_end:
            raise ValueError("Truncated directory")
        offset, size = struct.unpack_from(">II", data, cursor)
        cursor += 8
        end = data.find(b"\0", cursor, directory_end)
        if end < 0:
            raise ValueError("Unterminated archive name")
        name = data[cursor:end].decode("ascii")
        cursor = end + 1
        if size == 0:  # sg1/sg2 markers are not separate file contents.
            continue
        if offset + size > len(data):
            raise ValueError("Entry exceeds archive")
        payload = unpack(data[offset:offset + size])
        if not payload.startswith((b"Apt Data:", b"Apt constant file")):
            continue
        matches = []
        for match in re.finditer(rb"[ -~]{5,1024}", payload):
            value = match.group().decode("ascii")
            if SYMBOLS.search(value):
                matches.append({"offset": hex(match.start()), "symbol": value})
        result.append({"entry": name, "index": index, "decoded_size": len(payload), "symbols": matches})
    return result

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("asset_root", type=Path, help="Extracted game/_compiled directory")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    root = args.asset_root / "fe" / "ion"
    result = {"version": 1, "assets": {name: inspect(root / name) for name in ASSETS}}
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(f"Wrote frontend symbols to {args.output}")

if __name__ == "__main__":
    main()
