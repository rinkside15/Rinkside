"""PlayStation button art for the menus' button icons (shared/input/ps_buttons.cpp).

    py tools/content/ps_button_art.py [--preview sheet.png]
    py tools/content/ps_button_art.py --compare <dump dir> --game <game> --out sheet.png

--compare draws each icon file the game redrew (NHL_PS_BUTTONS_DUMP, tools/e2e/ps_button_icons.ps1)
beside the game's own one, at 4x, over the menus' dark blue.

Writes RinkSide's own drawings (no game art) into shared/assets/branding/ps/, embedded in the
game by shared/assets/branding/branding.rc.in:

  cross, circle, square, triangle   the face buttons: a dark disc (light rim) with the coloured symbol
  options, create, ps               Start, Back and Guide: a light pill / disc with a dark mark
  label_<text>                      dark lettering (L, R, L1, R1, L2, R2, L3, R3) that replaces
                                    LS, RS, LB, RB, LT, RT on the game's own white button shapes

Pictures are drawn large (the game scales them into each icon's footprint) and trimmed to
their opaque area when loaded. Needs Pillow; the lettering uses the bundled Archivo ExtraBold.
"""
import argparse
import pathlib

from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT = ROOT / "shared" / "assets" / "branding" / "ps"
FONT = ROOT / "shared" / "assets" / "branding" / "fonts" / "Archivo-ExtraBold.ttf"
S = 256  # drawing size of a disc

COLOURS = {"cross": (120, 170, 255), "circle": (255, 96, 96), "square": (240, 140, 214),
           "triangle": (64, 220, 168)}
DARK = (24, 24, 28, 255)
LABELS = ("L", "R", "L1", "R1", "L2", "R2", "L3", "R3")


def disc(size=S):
    """A light glossy disc with a soft darker rim, as the game's white button shapes."""
    img = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    pad = size // 32
    d.ellipse((pad, pad, size - pad, size - pad), fill=(150, 152, 158, 255))
    inner = size // 16
    for i in range(inner, size // 2):  # top-lit gradient, white to light grey
        t = (i - inner) / (size / 2 - inner)
        shade = int(250 - 34 * (1 - t) ** 2)
        d.ellipse((i, i + (size // 40) * (1 - t), size - i, size - i), fill=(shade, shade, shade + 2, 255))
        if i > inner + size // 10:
            break
    d.ellipse((inner + size // 10, inner + size // 10, size - inner - size // 10, size - inner - size // 10),
              fill=(246, 246, 248, 255))
    return img


def dark_disc(size=S):
    """The face buttons' disc: dark, with a light rim, so it reads on white bars and dark panels."""
    img = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    pad = size // 32
    d.ellipse((pad, pad, size - pad, size - pad), fill=(214, 216, 222, 255))
    rim = size // 14
    steps = size // 2 - rim
    for i in range(steps):  # top-lit, lighter towards the top
        t = i / steps
        shade = int(30 + 34 * (1 - t))
        d.ellipse((rim + i * 0.15, rim + i * 0.1, size - rim - i * 0.15, size - rim - i * 0.2),
                  fill=(shade, shade + 2, shade + 6, 255))
    return img


def face(name):
    img = dark_disc()
    d = ImageDraw.Draw(img)
    c = S // 2
    r = S * 0.27
    w = int(S * 0.115)
    colour = COLOURS[name] + (255,)
    if name == "cross":
        for a, b in (((-1, -1), (1, 1)), ((-1, 1), (1, -1))):
            d.line((c + a[0] * r, c + a[1] * r, c + b[0] * r, c + b[1] * r), fill=colour, width=w)
    elif name == "circle":
        d.ellipse((c - r, c - r, c + r, c + r), outline=colour, width=w)
    elif name == "square":
        q = r * 0.86
        d.rectangle((c - q, c - q, c + q, c + q), outline=colour, width=w)
    else:
        h = r * 1.05
        pts = [(c, c - h), (c + h * 0.98, c + h * 0.62), (c - h * 0.98, c + h * 0.62)]
        d.line(pts + [pts[0], pts[1]], fill=colour, width=w, joint="curve")
    return img


def pill(width, height):
    img = Image.new("RGBA", (width, height), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    rad = height // 2
    d.rounded_rectangle((0, 0, width - 1, height - 1), rad, fill=(150, 152, 158, 255))
    e = height // 14
    d.rounded_rectangle((e, e, width - 1 - e, height - 1 - e), rad - e, fill=(246, 246, 248, 255))
    return img


def options():
    img = pill(300, 256)
    d = ImageDraw.Draw(img)
    for k in (-1, 0, 1):
        y = 128 + k * 48
        d.rounded_rectangle((86, y - 12, 214, y + 12), 12, fill=DARK)
    return img


def create():
    img = pill(300, 256)
    d = ImageDraw.Draw(img)
    d.polygon([(150, 52), (214, 124), (174, 124), (174, 200), (126, 200), (126, 124), (86, 124)], fill=DARK)
    return img


def ps():
    img = disc()
    d = ImageDraw.Draw(img)
    font = ImageFont.truetype(str(FONT), int(S * 0.42))
    d.text((S / 2, S / 2 + S * 0.02), "PS", font=font, fill=DARK, anchor="mm")
    return img


def label(text):
    """Dark lettering, condensed like the game's own LB / LT / LS."""
    font = ImageFont.truetype(str(FONT), 200)
    box = font.getbbox(text)
    img = Image.new("RGBA", (box[2] - box[0] + 20, box[3] - box[1] + 20), (0, 0, 0, 0))
    ImageDraw.Draw(img).text((10 - box[0], 10 - box[1]), text, font=font, fill=DARK)
    return img.resize((int(img.width * 0.84), img.height), Image.LANCZOS)


def pixels_any(art_x360, raw):
    """An icon file's picture; the game stores a redrawn texture uncompressed."""
    try:
        return art_x360.pixels(raw)
    except ValueError:
        for name, off, size in art_x360.big_entries(raw):
            part = raw[off:off + size]
            if part[:4] == b"XPR2":
                im = art_x360.pixels(art_x360.big_replace(raw, name, art_x360.refpack_compress(part)))
                # The redrawn 8888 texture keeps the DXT fetch swizzle, which reads red and
                # blue the other way round from art_x360's 8888 order (as the game shows it).
                r, g, b, a = im.split()
                return Image.merge("RGBA", (b, g, r, a))
        raise


def compare(dump, game, out):
    import sys
    sys.path.insert(0, str(ROOT / "tools" / "content"))
    import art_x360
    art = game / "_compiled" / "fe" / "ion" / "external" / "ion_sports07" / "platform" / "proxy" / "art"
    files = sorted(dump.glob("*.big"))
    if not files:
        raise SystemExit(f"no redrawn icons in {dump}")
    cell, cols = 300, 6
    sheet = Image.new("RGBA", (cell * cols, cell * ((len(files) + cols - 1) // cols)), (34, 42, 58, 255))
    d = ImageDraw.Draw(sheet)
    for i, f in enumerate(files):
        x, y = (i % cols) * cell, (i // cols) * cell
        for k, src in enumerate((art / f.name, f)):
            im = pixels_any(art_x360, src.read_bytes())
            im = im.resize((im.width * 4, im.height * 4), Image.NEAREST)
            sheet.alpha_composite(im.crop((0, 0, min(im.width, 140), min(im.height, 256))), (x + 8 + k * 146, y + 8))
        d.text((x + 8, y + cell - 22), f.stem, fill=(255, 255, 255, 255))
    sheet.save(out)
    print(f"{len(files)} icons -> {out}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--preview", help="also write a contact sheet of the pictures here")
    ap.add_argument("--compare", help="a folder of icon files the game redrew (NHL_PS_BUTTONS_DUMP)")
    ap.add_argument("--game", help="with --compare: the game folder (its _compiled has the originals)")
    ap.add_argument("--out", help="with --compare: the sheet to write")
    args = ap.parse_args()
    if args.compare:
        compare(pathlib.Path(args.compare), pathlib.Path(args.game), args.out)
        return
    OUT.mkdir(parents=True, exist_ok=True)
    pictures = {n: face(n) for n in COLOURS}
    pictures.update(options=options(), create=create(), ps=ps())
    pictures.update({f"label_{t.lower()}": label(t) for t in LABELS})
    for name, img in pictures.items():
        img.save(OUT / f"{name}.png", optimize=True)
        print(f"{name}.png {img.width}x{img.height}")
    if not args.preview:
        return
    cell = 300
    sheet = Image.new("RGBA", (cell * 6, cell * 3), (34, 42, 58, 255))
    for i, (name, img) in enumerate(pictures.items()):
        im = img.copy()
        im.thumbnail((cell - 40, cell - 40))
        sheet.alpha_composite(im, ((i % 6) * cell + 20, (i // 6) * cell + 20))
    sheet.save(args.preview)


if __name__ == "__main__":
    main()
