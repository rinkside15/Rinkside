"""Menu photos and logos for the Xbox 360 game, drawn by Puck Peak's art code.

Puck Peak (the PS3 roster updater, ../puckpeak-nhl-legacy-rosters) plans who
gets which picture (art.portraits.plan: portrait ids in the roster, logo links
per team) and draws the pictures (art.images: head cut-outs, the five logo
styles). Its art files hold DDS images; the Xbox game's hold XPR2 textures
(tools/content/xpr2.py). This module swaps the three functions of art.install that
touch the image format for Xbox ones, so its make_portrait / make_logo build
Xbox art files from Xbox templates (the player's own _compiled files), and
writes them into <game>/_mods (roster_pack.py ships them).

    write(game, art, puckpeak)   art = (portraits, logos, names) of a Puck Peak build
"""
import concurrent.futures
import io
import json
import pathlib
import struct

import xpr2
from ui_patch import big_entries, big_replace, refpack_decode

ART = "fe/ion/artassets"
PORTRAIT_TEMPLATE = 100       # the game's portrait new ones are made from (as Puck Peak)


# --- RefPack -------------------------------------------------------------------
def refpack_compress(data):
    """RefPack (EA's LZ77) with a hash-chain matcher."""
    n = len(data)
    out = bytearray(b"\x10\xfb" + n.to_bytes(3, "big"))
    heads, chain = {}, [0] * n
    lit_start = pos = 0

    def emit_literals(end, keep):
        """Literals [lit_start, end) as 4-byte runs, leaving `keep` (0-3) for the next copy."""
        nonlocal lit_start
        while end - lit_start - keep >= 4:
            run = min(112, (end - lit_start - keep) & ~3)
            out.append(0xE0 | ((run - 4) >> 2))
            out.extend(data[lit_start:lit_start + run])
            lit_start += run

    def insert(i):
        if i + 3 <= n:
            key = data[i:i + 3]
            chain[i] = heads.get(key, -1)
            heads[key] = i

    while pos < n:
        best_len = best_off = 0
        if pos + 3 <= n:
            cand, tries = heads.get(data[pos:pos + 3], -1), 0
            limit = min(1028, n - pos)
            while cand >= 0 and pos - cand <= 131072 and tries < 24:
                length = 3
                while length < limit and data[cand + length] == data[pos + length]:
                    length += 1
                off = pos - cand
                ok = (length >= 3 and off <= 1024) or (length >= 4 and off <= 16384) or length >= 5
                if ok and length > best_len:
                    best_len, best_off = length, off
                    if length == limit:
                        break
                cand, tries = chain[cand], tries + 1
        if best_len:
            pending = pos - lit_start
            emit_literals(pos, pending & 3)
            lit = pos - lit_start
            o, c = best_off - 1, best_len
            if c <= 10 and best_off <= 1024:
                out += bytes((((o >> 3) & 0x60) | ((c - 3) << 2) | lit, o & 0xFF))
            elif c <= 67 and best_off <= 16384:
                out += bytes((0x80 | (c - 4), (lit << 6) | (o >> 8), o & 0xFF))
            else:
                c -= 5
                out += bytes((0xC0 | ((o >> 12) & 0x10) | ((c >> 6) & 0x0C) | lit, (o >> 8) & 0xFF, o & 0xFF,
                              c & 0xFF))
            out += data[pos - lit:pos]
            for i in range(pos, pos + best_len):
                insert(i)
            pos += best_len
            lit_start = pos
        else:
            insert(pos)
            pos += 1
    emit_literals(n, (n - lit_start) & 3)
    out.append(0xFC | (n - lit_start))
    out += data[lit_start:]
    return bytes(out)


# --- art files -----------------------------------------------------------------
def _texture_part(art):
    """(part name, XPR2 texture) of an art file."""
    for name, off, size in big_entries(art):
        part = art[off:off + size]
        if size and part[:2] == b"\x10\xfb":
            data = refpack_decode(part)[0]
            if data[:4] == b"XPR2":
                return name, xpr2.Texture(data)
    raise ValueError("no XPR2 texture in this art file")


def template_size(art):
    t = _texture_part(art)[1]
    return t.width, t.height


def pixels(art):
    """The art file's picture as a Pillow RGBA image."""
    from PIL import Image
    t = _texture_part(art)[1]
    lin = t.linear()
    if t.format == xpr2.FMT_8888:
        b, g, r, a = Image.frombytes("RGBA", (t.width, t.height), lin).split()
        return Image.merge("RGBA", (r, g, b, a))
    fourcc = {xpr2.FMT_DXT1: b"DXT1", xpr2.FMT_DXT23: b"DXT3", xpr2.FMT_DXT45: b"DXT5"}[t.format]
    header = (b"DDS " + struct.pack("<7I", 124, 0x81007, t.height, t.width, len(lin), 0, 0) + bytes(44)
              + struct.pack("<2I4s5I", 32, 4, fourcc, 0, 0, 0, 0, 0) + struct.pack("<5I", 0x1000, 0, 0, 0, 0))
    return Image.open(io.BytesIO(header + lin)).convert("RGBA")


def art_file(template, img):
    """A new art file: `template` (an Xbox art file) with the Pillow image `img` as its picture."""
    name, t = _texture_part(template)
    if img.size != (t.width, t.height):
        raise ValueError(f"the picture must be {t.width} x {t.height}")
    img = img.convert("RGBA")
    if t.format == xpr2.FMT_8888:
        body = img.tobytes("raw", "BGRA")
    elif t.format == xpr2.FMT_DXT45:
        buf = io.BytesIO()
        img.save(buf, "DDS", pixel_format="DXT5")
        body = buf.getvalue()[128:]
    else:
        raise ValueError(f"texture format {t.format} is not handled")
    return big_replace(template, name, refpack_compress(t.with_linear(body)))


def saturation(template):
    """Average saturation (0-1) of the opaque pixels of an art file's picture (as Puck Peak's)."""
    img = pixels(template)
    px = img.load()
    found = []
    for y in range(0, img.height, 4):
        for x in range(0, img.width, 4):
            p = px[x, y]
            if p[3] > 128 and max(p[:3]):
                found.append((max(p[:3]) - min(p[:3])) / max(p[:3]))
    return sum(found) / len(found) if found else 0.0


# --- the whole set ---------------------------------------------------------------
def write(game, art, say=print, workers=12):
    """Make every portrait and logo of a Puck Peak plan into <game>/_mods. Returns (made, failed)."""
    from legacy_roster.art import install, lab
    from legacy_roster.art.photopack import PhotoPack, PictureCache
    install.art_file, install._template_size, install._saturation = art_file, template_size, saturation
    game = pathlib.Path(game)
    portraits, logos = art[0], art[1]

    def read(rel):
        p = game / "_compiled" / rel
        return p.read_bytes() if p.is_file() else None

    def put(rel, data):
        target = game / "_mods" / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        target.unlink(missing_ok=True)  # a hard link here would write through into the game's own file
        target.write_bytes(data)

    # What each file was made from (link + drawing version): an unchanged picture is not drawn again.
    sources_file = game / "_mods" / "art-sources.json"
    try:
        sources = json.loads(sources_file.read_text())
        adopt = False
    except (OSError, ValueError):
        sources, adopt = {}, True  # files of a build before this list existed count as current once

    def current(rels, source):
        if adopt and all((game / "_mods" / rel).is_file() for rel in rels.values()):
            sources.update({rel: source for rel in rels.values()})
            return True
        return all(sources.get(rel) == source and (game / "_mods" / rel).is_file() for rel in rels.values())

    p_templates = {k: read(f"{ART}/{k}/p0_4000/p{PORTRAIT_TEMPLATE}.big") for k in install.PORTRAIT_KINDS}
    pack, cache = PhotoPack.open(), PictureCache()
    jobs = []
    for aid, url in sorted(portraits.items()):
        rels = {k: f"{ART}/{k}/{lab.portrait_folder(aid)}/p{aid}.big" for k in install.PORTRAIT_KINDS}
        if not current(rels, url + install.PORTRAIT_DRAWING):
            jobs.append((url + install.PORTRAIT_DRAWING, lambda u=url: install.make_portrait(u, p_templates, pack, cache),
                         rels))
    for aid, (url, colours) in sorted(logos.items()):
        templates = {}
        for folder, prefix in install.logo_kinds(aid):
            t = read(f"{ART}/{folder}/{prefix}{aid}.big") or read(f"{ART}/{folder}/{prefix}0.big")
            if t:
                templates[(folder, prefix)] = t
        rels = {(f, p): f"{ART}/{f}/{p}{aid}.big" for f, p in templates}
        if not current(rels, url + install.LOGO_DRAWING):
            jobs.append((url + install.LOGO_DRAWING,
                         lambda u=url, c=colours, t=templates: install.make_logo(u, c, t, pack, cache), rels))
    made = failed = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as pool:
        futures = {pool.submit(fn): (url, rels) for url, fn, rels in jobs}
        for k, fut in enumerate(concurrent.futures.as_completed(futures), 1):
            url, rels = futures[fut]
            try:
                files = fut.result()
            except Exception as err:  # noqa: BLE001 - a photo that will not download: skip it
                files, why = None, str(err) or type(err).__name__
            else:
                why = "no head found in it"
            if files is None:
                failed += 1
                say(f"skipped {url}: {why}")
                continue
            for key, rel in rels.items():
                put(rel, files[key])
                sources[rel] = url
            made += 1
            if k % 50 == 0:
                say(f"pictures: {k} of {len(jobs)}")
                sources_file.write_text(json.dumps(sources))
    sources_file.write_text(json.dumps(sources))
    say(f"pictures: {made} made, {failed} skipped, {len(portraits) + len(logos) - len(jobs)} unchanged")
    fill_missing(game, portraits, say)
    return made, failed


def fill_missing(game, portraits, say=print):
    """A player given a new portrait number whose photo could not be made (a league's grey
    stand-in) gets the game's silhouette under that number, not a blank picture."""
    from legacy_roster.art import install, lab
    game = pathlib.Path(game)
    filled = 0
    for aid in portraits:
        for kind in install.PORTRAIT_KINDS:
            rel = f"{ART}/{kind}/{lab.portrait_folder(aid)}/p{aid}.big"
            if (game / "_mods" / rel).is_file() or (game / "_compiled" / rel).is_file():
                continue
            target = game / "_mods" / rel
            target.parent.mkdir(parents=True, exist_ok=True)
            target.unlink(missing_ok=True)
            target.write_bytes((game / "_compiled" / ART / kind / "silhouettes" / "p60000.big").read_bytes())
            filled += 1
    if filled:
        say(f"pictures: {filled} silhouettes for photos that could not be made")
