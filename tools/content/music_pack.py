"""Installs a PS3 music pack (e.g. "Sean's Arena & Menu Music Revamp v2", made for RPCS3) as
the game's soundtrack: <game>/_mods/audio, which tools/content/art_pack.py then ships to players
(chunks "music" and "loadloops").

    python tools/content/music_pack.py --pack "<...>/Sean's Arena & Menu Music Revamp v2" --game "<...>/game"

The pack's audio/ folder (anywhere under --pack: dev_hdd0/game/<title>/USRDIR/audio) holds:
  - audio/music/music_samples.sbs, .sbr, music_musicboxdata.bin: the soundtrack bank, the
    menus' and the arena's songs. The PS3 and 360 games use the same bank: big-endian, the
    songs EALayer3 (EA-AC codec 5), decoded in software on both. It replaces the game's own
    whole (same number of songs: the index .sbr and the playlist .bin keep their sizes).
    Copied as it is, after checks: the files' magic, the same number of songs as the game's
    bank, every song EALayer3.
  - audio/sfx/loadloopNNN.abk: the loading screen's loops, EA-XAS: rebuilt into the game's own
    banks by tools/content/abk_convert.py (the PS3 banks themselves play as silence on the 360).
Anything else in the pack is reported and left out.

The game's own files come from <game>/_compiled; nothing there is changed. Checked in the game
by scripts/e2e/music_check.ps1 -Match (the banks the game opens, sound in the menus, on the loading
screen and in a match).
"""
import argparse
import collections
import pathlib
import re
import sys

import abk_convert

MUSIC = ("music_samples.sbs", "music_samples.sbr", "music_musicboxdata.bin")
CODEC_EALAYER3 = 5


def songs(sbs):
    """{codec: count} of the songs in a .sbs bank: each song's header block is 'H' (0x48), size
    0x0C, then its EA-AC header word (codec in bits 27-24)."""
    count = collections.Counter()
    for m in re.finditer(rb"\x48\x00\x00\x0c(....)", sbs, re.S):
        w = int.from_bytes(m.group(1), "big")
        if w >> 28 <= 1 and (w & 0x3FFFF) in (22050, 24000, 32000, 44100, 48000) and ((w >> 18) & 0x3F) < 8:
            count[(w >> 24) & 0x0F] += 1
    return count


def find_audio(pack):
    hits = [p for p in pathlib.Path(pack).rglob("audio") if p.is_dir() and (p / "music").is_dir()]
    if len(hits) != 1:
        raise SystemExit(f"{pack}: expected one audio folder with music/ in it, found {len(hits)}")
    return hits[0]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--pack", required=True, help="the music pack's folder")
    ap.add_argument("--game", required=True, help="the game folder (holds _compiled and _mods)")
    args = ap.parse_args()
    audio, game = find_audio(args.pack), pathlib.Path(args.game)
    compiled, mods = game / "_compiled" / "audio", game / "_mods" / "audio"

    # The soundtrack bank.
    files = {name: (audio / "music" / name).read_bytes() for name in MUSIC}
    own = {name: (compiled / "music" / name) for name in MUSIC}
    if files["music_samples.sbs"][:4] != b"SBKS" or files["music_samples.sbr"][:4] != b"SBKR":
        raise SystemExit("the pack's music_samples.sbs/.sbr are not EA sound banks (SBKS/SBKR)")
    for name in ("music_samples.sbr", "music_musicboxdata.bin"):
        if len(files[name]) != own[name].stat().st_size:
            raise SystemExit(f"{name}: {len(files[name])} bytes, the game's {own[name].stat().st_size}: "
                             "a pack with another number of songs is not supported")
    theirs, ours = songs(files["music_samples.sbs"]), songs(own["music_samples.sbs"].read_bytes())
    if set(theirs) != {CODEC_EALAYER3} or sum(theirs.values()) != sum(ours.values()):
        raise SystemExit(f"the pack's songs (codec: count) {dict(theirs)}, the game's {dict(ours)}: "
                         "expected as many songs, all EALayer3 (5)")
    (mods / "music").mkdir(parents=True, exist_ok=True)
    for name, data in files.items():
        (mods / "music" / name).unlink(missing_ok=True)  # a hard link here would write through into the game's own file
        (mods / "music" / name).write_bytes(data)
    print(f"soundtrack: {sum(theirs.values())} songs, EALayer3, {len(files['music_samples.sbs']) // 2**20} MB "
          f"-> {mods / 'music'}")

    # The loading screen's loops.
    loops = sorted((audio / "sfx").glob("loadloop*.abk")) if (audio / "sfx").is_dir() else []
    (mods / "sfx").mkdir(parents=True, exist_ok=True)
    for src in loops:
        base = compiled / "sfx" / src.name
        if not base.is_file():
            print(f"{src.name}: the game has no {src.name}: left out")
            continue
        out, info = abk_convert.convert(src.read_bytes(), base.read_bytes())
        corr = abk_convert.lr_correlation(info["pcm"], info["channels"])
        if info["channels"] == 2 and corr < 0.1:
            raise SystemExit(f"{src.name}: the decoded channels do not look like stereo music (L/R {corr:.2f})")
        (mods / "sfx" / src.name).unlink(missing_ok=True)
        (mods / "sfx" / src.name).write_bytes(out)
        print(f"{src.name}: {info['samples'] / info['rate']:.1f} s, {len(out) // 1024} KB")

    known = {audio / "music" / n for n in MUSIC} | set(loops)
    for p in sorted(audio.rglob("*")):
        if p.is_file() and p not in known:
            print(f"left out (not supported): {p.relative_to(audio)}")
    print("check it in the game: scripts\\e2e\\music_check.ps1 -Match -GameRoot", game)


if __name__ == "__main__":
    sys.exit(main())
