"""Move NHL Legacy roster saves between the PS3 and this Xbox 360 build.

Both versions write the same roster save: a 0x2C-byte wrapper (CRCs, sizes,
zlib) around the same roster database. Only the 16-byte magic differs:
"PS3RosterFile" on PS3, "RosterFile" here, and neither CRC covers it. That
makes PS3 roster tools such as the Puck Peak roster updater
(github.com/MatusRiedl/puckpeak-nhl-legacy-rosters) usable with this build:

  python tools/content/roster_xbox.py export <Xbox roster save> <SYS-DATA>
      Xbox roster save -> PS3 SYS-DATA (e.g. for `legacy_roster export-roster`)
  python tools/content/roster_xbox.py install <SYS-DATA or roster save> <user_data_root> [--name NAME]
      Install a roster as a new save for every profile in the game's user data
      folder (the --user_data_root the game runs with); it shows up in
      Customize > Save/Load/Delete > Load > Rosters.

Online, players are only matched (and can only join each other) with the same
roster, so everyone in a match must install the same file.
"""
import argparse
import datetime
import pathlib
import struct
import zlib

TITLE_ID = 0x454109EC
XBOX_MAGIC = b"RosterFile"
PS3_MAGIC = b"PS3RosterFile"
CONTENT_SAVEGAME = 1
DEVICE_HDD = 1


def _bzip2_table():
    table = []
    for i in range(256):
        crc = i << 24
        for _ in range(8):
            crc = ((crc << 1) ^ 0x04C11DB7 if crc & 0x80000000 else crc << 1) & 0xFFFFFFFF
        table.append(crc)
    return table


_BZIP2 = _bzip2_table()


def crc32_bzip2(data):
    crc = 0xFFFFFFFF
    for b in data:
        crc = ((crc << 8) & 0xFFFFFFFF) ^ _BZIP2[(crc >> 24) ^ b]
    return crc ^ 0xFFFFFFFF


def check(raw):
    """Raises unless `raw` is an intact roster save of either platform."""
    if not (raw.startswith(XBOX_MAGIC) or raw.startswith(PS3_MAGIC)):
        raise SystemExit("not a roster save (no RosterFile / PS3RosterFile magic)")
    if zlib.crc32(raw[0x1C:]) != struct.unpack_from(">I", raw, 0x10)[0]:
        raise SystemExit("file CRC mismatch: the roster save is damaged")
    section = struct.unpack_from(">I", raw, 0x24)[0]
    if len(raw) != 0x2C + section or crc32_bzip2(raw[0x2C:]) != struct.unpack_from(">I", raw, 0x28)[0]:
        raise SystemExit("section CRC mismatch: the roster save is damaged")


def with_magic(raw, magic):
    return magic.ljust(0x10, b"\0") + raw[0x10:]


# The game names its saves "<KIND><version><user's name>" ("USER PROFILE1",
# "ROSTER1My roster") and lists a save under Rosters only with this prefix.
ROSTER_PREFIX = "ROSTER1"


def content_header(display_name, file_name, xuid):
    """XCONTENT_AGGREGATE_DATA as the runtime keeps it in Headers/<type>/<file>.header."""
    h = bytearray(0x148)
    struct.pack_into(">II", h, 0, DEVICE_HDD, CONTENT_SAVEGAME)
    name = (ROSTER_PREFIX + display_name).encode("utf-16-be")[:254]
    h[8:8 + len(name)] = name
    fname = file_name.encode("ascii")[:42]
    h[0x108:0x108 + len(fname)] = fname
    struct.pack_into(">QI", h, 0x138, xuid, TITLE_ID)
    return bytes(h)


def export(args):
    raw = pathlib.Path(args.save).read_bytes()
    check(raw)
    pathlib.Path(args.out).write_bytes(with_magic(raw, PS3_MAGIC))
    print(f"wrote {args.out}")


def install(args):
    raw = pathlib.Path(args.roster).read_bytes()
    check(raw)
    raw = with_magic(raw, XBOX_MAGIC)
    root = pathlib.Path(args.user_data_root)
    profiles = [p for p in root.iterdir() if p.is_dir() and len(p.name) == 16
                and all(c in "0123456789ABCDEFabcdef" for c in p.name)]
    if not profiles:
        raise SystemExit(f"no profiles in {root}: start the game once with this --user_data_root")
    now = datetime.datetime.now()
    file_name = "ROSTER " + now.strftime("%Y%m%d%H%M%S")
    display = args.name or now.strftime("Roster %Y-%m-%d %H:%M")
    for profile in profiles:
        title = profile / f"{TITLE_ID:08X}"
        folder = title / f"{CONTENT_SAVEGAME:08X}" / file_name
        folder.mkdir(parents=True, exist_ok=True)
        (folder / file_name).write_bytes(raw)
        headers = title / "Headers" / f"{CONTENT_SAVEGAME:08X}"
        headers.mkdir(parents=True, exist_ok=True)
        (headers / f"{file_name}.header").write_bytes(
            content_header(display, file_name, int(profile.name, 16)))
        print(f"installed '{display}' for profile {profile.name}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("export", help="Xbox roster save -> PS3 SYS-DATA")
    p.add_argument("save")
    p.add_argument("out")
    p.set_defaults(fn=export)
    p = sub.add_parser("install", help="install a SYS-DATA / roster save for every profile")
    p.add_argument("roster")
    p.add_argument("user_data_root")
    p.add_argument("--name", help="name shown in the game's load list")
    p.set_defaults(fn=install)
    args = ap.parse_args()
    args.fn(args)


if __name__ == "__main__":
    main()
