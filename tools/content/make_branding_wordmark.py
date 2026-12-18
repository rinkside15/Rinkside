"""Build shared/assets/branding/rinkside-wordmark.png (emblem beside the RINKSIDE
lettering) from rinkside-logo.png and rinkside-title.png. Standard library only.

    python tools/content/make_branding_wordmark.py

The wordmark fills the wide "EA SPORTS" slots in the game's menus; the stacked
title and the bare emblem fill the others (shared/frontend/branding_assets.cpp).
"""
import struct
import zlib
from pathlib import Path

BRANDING = Path(__file__).resolve().parents[2] / "shared" / "assets" / "branding"


def read_png(path):
    data = path.read_bytes()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", path
    pos, idat, w = 8, b"", 0
    while pos < len(data):
        n, kind = struct.unpack_from(">I4s", data, pos)
        body = data[pos + 8:pos + 8 + n]
        if kind == b"IHDR":
            w, h, depth, color, _, _, interlace = struct.unpack(">IIBBBBB", body)
            assert depth == 8 and color == 6 and interlace == 0, "expects 8-bit RGBA, not interlaced"
        elif kind == b"IDAT":
            idat += body
        pos += 12 + n
    raw, stride = zlib.decompress(idat), w * 4
    px, prev = bytearray(), bytearray(stride)
    for y in range(h):
        f, line = raw[y * (stride + 1)], bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - 4] if i >= 4 else 0
            b = prev[i]
            c = prev[i - 4] if i >= 4 else 0
            if f == 1:
                line[i] = (line[i] + a) & 255
            elif f == 2:
                line[i] = (line[i] + b) & 255
            elif f == 3:
                line[i] = (line[i] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        px += line
        prev = line
    return w, h, px


def write_png(path, w, h, px):
    raw = b"".join(b"\0" + bytes(px[y * w * 4:(y + 1) * w * 4]) for y in range(h))
    chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
                     + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def opaque_rows(w, h, px, x0=0, x1=None):
    x1 = w if x1 is None else x1
    return [any(px[(y * w + x) * 4 + 3] > 24 for x in range(x0, x1, 2)) for y in range(h)]


def bbox(w, h, px, y0=0, y1=None):
    y1 = h if y1 is None else y1
    xs, ys = [], []
    for y in range(y0, y1):
        for x in range(w):
            if px[(y * w + x) * 4 + 3] > 24:
                xs.append(x)
                ys.append(y)
    return min(xs), min(ys), max(xs) + 1, max(ys) + 1


def crop(w, px, box):
    x0, y0, x1, y1 = box
    out = bytearray()
    for y in range(y0, y1):
        out += px[(y * w + x0) * 4:(y * w + x1) * 4]
    return x1 - x0, y1 - y0, out


def scale(w, h, px, nw, nh):
    """Box-filter resample (premultiplied) to nw x nh."""
    out = bytearray(nw * nh * 4)
    for oy in range(nh):
        sy0, sy1 = oy * h // nh, max(oy * h // nh + 1, (oy + 1) * h // nh)
        for ox in range(nw):
            sx0, sx1 = ox * w // nw, max(ox * w // nw + 1, (ox + 1) * w // nw)
            r = g = b = a = n = 0
            for y in range(sy0, sy1):
                for x in range(sx0, sx1):
                    o = (y * w + x) * 4
                    al = px[o + 3]
                    r += px[o] * al
                    g += px[o + 1] * al
                    b += px[o + 2] * al
                    a += al
                    n += 1
            o = (oy * nw + ox) * 4
            out[o:o + 4] = bytes((r // a, g // a, b // a, a // n)) if a else b"\0\0\0\0"
    return out


def main():
    lw, lh, logo = read_png(BRANDING / "rinkside-logo.png")
    tw, th, title = read_png(BRANDING / "rinkside-title.png")
    rows = opaque_rows(tw, th, title)
    # The lettering is the last opaque band of the stacked title, below a clear gap.
    y = th - 1
    while not rows[y]:
        y -= 1
    text_bottom = y + 1
    while rows[y]:
        y -= 1
    text = crop(tw, title, bbox(tw, th, title, y + 1, text_bottom))
    emblem = crop(lw, logo, bbox(lw, lh, logo))

    text_h = 96
    text_w = text[0] * text_h // text[1]
    emblem_h = text_h * 2
    emblem_w = emblem[0] * emblem_h // emblem[1]
    gap, pad = text_h // 3, 8
    W, H = pad + emblem_w + gap + text_w + pad, emblem_h + 2 * pad
    out = bytearray(W * H * 4)
    for (sw, sh, spx), (nw, nh), (dx, dy) in (
            (emblem, (emblem_w, emblem_h), (pad, pad)),
            (text, (text_w, text_h), (pad + emblem_w + gap, pad + (emblem_h - text_h) // 2))):
        small = scale(sw, sh, spx, nw, nh)
        for yy in range(nh):
            out[((dy + yy) * W + dx) * 4:((dy + yy) * W + dx + nw) * 4] = small[yy * nw * 4:(yy + 1) * nw * 4]
    write_png(BRANDING / "rinkside-wordmark.png", W, H, out)
    print(f"rinkside-wordmark.png {W}x{H}")


if __name__ == "__main__":
    main()
