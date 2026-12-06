"""The 2026-27 jerseys, pants and socks of the PS3 mod "26-27 Conversion" (BETA 1.0)
on the Xbox 360: every NHL team's home and away Fanatics jerseys, name and number
placement, pants and socks, in this season's slots (Utah in Arizona's, Seattle and
Vegas in the All-Star ones, as the community rosters have them).

The mod is RPCS3 loose files (Main Release/BLUS31540/USRDIR/rendering/...). Each of
its texture files has an Xbox twin in the game's _compiled (`.rpsgl` -> `.rx2`):
every raster the two share is drawn into the Xbox file (tools/content/rx2.py: same size and
format, so the mod's 2048 x 2048 jerseys come in at the Xbox's 1024 x 1024). The
PS3's normal maps keep X in alpha and Y in green (DXT5); the Xbox's are two-channel
(DXN, X in red). The name and number masks (`name_*`) are 32-bit on both. The
jersey select pictures (fe/ion/artassets/jerseys) go through tools/content/art_x360.py.
Nothing else of the mod is used (rosters, menus, ice, arenas, goalie helmets): the players'
equipment stays the roster's (tools/content/roster_gear.py).

    python tools/content/jerseys_x360.py --game "<...>/NHL Legacy/game" --mod "26-27 Conversion.zip.zip" --out <dir>

writes <dir>/rendering/{jersey,pant,sock}/*.rx2 and <dir>/fe/ion/artassets/jerseys/*.big
(default <dir>: <game>/_mods).
"""
import argparse
import pathlib
import re
import struct
import sys
import zipfile

import rx2

KINDS = ("jersey", "pant", "sock")
ROOT = "Main Release/BLUS31540/USRDIR/rendering/"  # under the zip's 26-27Extras/
MENU = "Main Release/BLUS31540/USRDIR/fe/ion/artassets/jerseys/"
# A raster descriptor in a PS3 RenderWare header: 00000de1, 8 bytes, 0000xxxx 00000000, width, height, mips.
PS3_SIZE = re.compile(rb"\x00\x00\x0d\xe1.{8}\x00\x00..\x00\x00\x00\x00", re.S)


def ps3_argb(raw):
    """{name: picture} of a PS3 file of uncompressed ARGB rasters (the name masks), which
    Puck Peak's rpsgl reader does not take: data after the header, one raster after the other."""
    from PIL import Image
    hs = struct.unpack_from(">I", raw, 0x44)[0]
    names = [m.group(1).decode() for m in re.finditer(rb"([A-Za-z0-9_]+)\.Raster\x00", raw[:hs])]
    sizes = [struct.unpack_from(">HHB", raw, m.end()) for m in PS3_SIZE.finditer(raw[:hs])]
    out, at = {}, hs
    for name, (w, h, mips) in zip(names, sizes):
        a, r, g, b = Image.frombytes("RGBA", (w, h), raw[at:at + w * h * 4]).split()
        out[name] = Image.merge("RGBA", (r, g, b, a))
        at += sum(max(1, w >> k) * max(1, h >> k) * 4 for k in range(mips))
    return out


def ps3_pictures(raw):
    """{name: picture} of a PS3 texture file."""
    from legacy_roster.art import rpsgl
    f = rpsgl.Rpsgl(raw)
    if f.rasters and all(r["format"] for r in f.rasters.values()):
        return {name: f.image(name) for name in f.rasters}
    return ps3_argb(bytes(f.data))


def xbox_normal(img):
    """A PS3 normal map (X in alpha, Y in green) as the Xbox's (X in red, Y in green)."""
    from PIL import Image
    _, g, _, a = img.convert("RGBA").split()
    zero = Image.new("L", img.size, 0)
    return Image.merge("RGBA", (a, g, zero, Image.new("L", img.size, 255)))


def convert(raw, template):
    """The Xbox file `template` (bytes) with the PS3 file `raw`'s rasters drawn in, or None
    when they share none. A file of one raster on each side is paired whatever the names
    (the mod swaps two sock files' rasters)."""
    pictures, x = ps3_pictures(raw), rx2.Rx2(template)
    pairs = [(n, n) for n in pictures if n in x.rasters]
    if not pairs and len(pictures) == 1 and len(x.rasters) == 1:
        pairs = [(next(iter(pictures)), next(iter(x.rasters)))]
    if not pairs:
        return None
    for mine, theirs in pairs:
        img = pictures[mine]
        if x.rasters[theirs]["xenos"] == rx2.FMT_DXN:
            img = xbox_normal(img)
        x.replace(theirs, img)
    return x.build()


def mod_files(zf):
    """(kind, stem, zip entry) of the mod's texture files that are jerseys, pants or socks."""
    for info in zf.infolist():
        name = info.filename
        if info.is_dir() or ROOT not in name or not name.endswith(".rpsgl"):
            continue
        parts = name.split(ROOT, 1)[1].split("/")
        if len(parts) == 2 and parts[0] in KINDS:
            yield parts[0], parts[1][:-len(".rpsgl")], info


def menu_picture(raw, template):
    """The Xbox jersey select picture `template` (bytes) showing the PS3 one `raw`."""
    import io
    from PIL import Image
    import art_x360
    from legacy_roster.art import bigf
    img = Image.open(io.BytesIO(bigf.ArtFile(raw).image())).convert("RGBA")
    size = art_x360.template_size(template)
    if img.size != size:
        img = img.resize(size, Image.LANCZOS)
    return art_x360.art_file(template, img)


def write(game, mod, out, say=print):
    """Convert the mod's jerseys, pants and socks into <out>/rendering. Returns the files written."""
    game, out = pathlib.Path(game), pathlib.Path(out)
    written = skipped = 0
    with zipfile.ZipFile(mod) as zf:
        for kind, stem, info in sorted(mod_files(zf), key=lambda t: (t[0], t[1])):
            template = game / "_compiled" / "rendering" / kind / f"{stem}.rx2"
            if not template.is_file():
                say(f"{kind}/{stem}: the game has no such file; skipped")
                skipped += 1
                continue
            blob = convert(zf.read(info), template.read_bytes())
            if blob is None:
                say(f"{kind}/{stem}: no raster in common; skipped")
                skipped += 1
                continue
            target = out / "rendering" / kind / f"{stem}.rx2"
            target.parent.mkdir(parents=True, exist_ok=True)
            target.unlink(missing_ok=True)  # a hard link here would write through into the game's own file
            target.write_bytes(blob)
            written += 1
        for info in zf.infolist():
            if MENU not in info.filename or not info.filename.endswith(".big"):
                continue
            rel = "fe/ion/artassets/jerseys/" + info.filename.split(MENU, 1)[1]
            template = game / "_compiled" / rel
            if "/" in rel[len("fe/ion/artassets/jerseys/"):] or not template.is_file():
                skipped += 1
                continue
            target = out / rel
            target.parent.mkdir(parents=True, exist_ok=True)
            target.unlink(missing_ok=True)
            target.write_bytes(menu_picture(zf.read(info), template.read_bytes()))
            written += 1
    say(f"2026-27 jerseys, pants, socks and jersey pictures: {written} files ({skipped} skipped)")
    return written


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--game", required=True, help="the game folder (holds _compiled)")
    ap.add_argument("--mod", required=True, help='the mod\'s zip ("26-27 Conversion.zip.zip")')
    ap.add_argument("--out", help="where rendering/ goes (default <game>/_mods)")
    ap.add_argument("--puckpeak", help="the Puck Peak roster updater repo (its texture reader)")
    args = ap.parse_args()
    if args.puckpeak:
        sys.path.insert(0, args.puckpeak)
    write(args.game, args.mod, args.out or pathlib.Path(args.game) / "_mods")


if __name__ == "__main__":
    main()
