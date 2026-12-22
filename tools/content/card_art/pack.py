"""Grades the rendered layers and packs each card into shared/assets/card-art/<id>.jpg (see nhl_card_sheet.h).

    pack.py <folder of layers> <output folder> [id ...]

A folder holds <id>_back.png (opaque), <id>_hero.png (with alpha, optional) and <id>_lit_back.png (the scene in its other
light, optional), all 4:1. The grade (bloom from the bright parts, contrast, darker ends) is worked out once on the
whole picture and applied to every layer, so the layers still line up in colour.
"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image
from scipy.ndimage import distance_transform_edt, gaussian_filter

W, H = 1024, 256
PIXEL = {"pixel_quest"}  # pixel art: packed as it is, no grade
FLAT = {"comic_pow", "great_wave", "frutiger_metro"}  # print and vector art: no bloom, hardly any vignette
GRADE = {"neon": dict(bloom=.6, sat=1.2, con=.3), "classic": dict(sat=0, bloom=0, con=.7, vig=.3), "frutiger_aero": dict(vig=.22),
         "chalk_talk": dict(bloom=.12), "hot_air_balloons": dict(vig=.25), "cherry_blossom": dict(vig=.25)}


def blur(a, r):
    return gaussian_filter(a, (r, r, 0), truncate=3)


def load(path, mode):
    return np.asarray(Image.open(path).convert(mode).resize((W, H), Image.LANCZOS), np.float32) / 255


def grader(whole, bloom=.34, sat=1.12, con=.45, vig=.42, lift=(0, 0, .015)):
    bright = (np.clip(whole - .62, 0, 1) / .38 * whole).astype(np.float32)
    glow = (blur(bright, H * .02) * .5 + blur(bright, H * .07) * .6 + blur(bright, H * .2) * .7) * bloom
    y, x = np.mgrid[0:H, 0:W].astype(np.float32)
    ends = 1 - vig * np.clip(((x / W - .5) * 1.9) ** 2 + ((y / H - .5) * 1.15) ** 2, 0, 1) ** 1.3

    def grade(a, k=1.0):
        a = 1 - (1 - a) * (1 - np.clip(glow * k, 0, 1))
        grey = a @ np.array([.2126, .7152, .0722], np.float32)
        a = np.clip(grey[..., None] + (a - grey[..., None]) * sat, 0, 1)
        a = a + (a * a * (3 - 2 * a) - a) * con
        a = a + np.array(lift, np.float32) * (1 - a)
        return np.clip(a * ends[..., None], 0, 1)

    return grade


def spread(rgb, alpha):
    """The hero's colours carried past its edge, so filtering and JPEG never mix the empty part in."""
    if not (alpha > .5).any():
        return rgb
    near = distance_transform_edt(alpha < .5, return_distances=False, return_indices=True)
    out = rgb[near[0], near[1]]
    soft = blur(out.astype(np.float32), 2)
    far = np.clip(distance_transform_edt(alpha < .5) / 6, 0, 1)[..., None]
    away = np.clip((distance_transform_edt(alpha < .5) - 8) / 24, 0, 1)[..., None]  # far off it, one flat colour: it costs nothing
    fill = (soft * (1 - away) + rgb[alpha > .5].mean(0) * away)
    return np.where((alpha < .5)[..., None], out * (1 - far) + fill * far, rgb)


def save(out, card, parts):
    out.mkdir(parents=True, exist_ok=True)
    path = out / f"{card}.jpg"
    Image.fromarray(np.concatenate(parts, 0)).save(path, quality=95 if card in PIXEL else 88, subsampling=0, optimize=True)
    return path.stat().st_size


def pack(folder: Path, out: Path, card: str) -> int:
    if card in PIXEL:
        return save(out, card, [np.asarray(Image.open(folder / f"{card}_back.png").convert("RGB"))] + [np.asarray(q.convert("RGB")) for q in (lambda h: (h, h.getchannel("A")))(Image.open(folder / f"{card}_hero.png"))])
    back, hero, alpha = load(folder / f"{card}_back.png", "RGB"), None, None
    if (folder / f"{card}_hero.png").exists():
        rgba = load(folder / f"{card}_hero.png", "RGBA")
        hero, alpha = rgba[..., :3], rgba[..., 3]
    look = dict(dict(bloom=0, vig=.12, con=.1, sat=1.05) if card in FLAT else {}, **GRADE.get(card, {}))
    whole = back if hero is None else back * (1 - alpha[..., None]) + hero * alpha[..., None]
    grade = grader(whole, **look)
    parts = [grade(back)]
    if hero is not None:
        h = grade(spread(hero, alpha), .6)
        parts += [h, np.repeat(alpha[..., None], 3, 2)]
    lit = folder / f"{card}_lit_back.png"
    if lit.exists():
        parts.append(grader(load(lit, "RGB"), **look)(load(lit, "RGB")))
    return save(out, card, [(a * 255 + .5).astype("uint8") for a in parts])


def main():
    folder, out = Path(sys.argv[1]), Path(sys.argv[2])
    cards = sys.argv[3:] or sorted(p.name[:-9] for p in folder.glob("*_back.png") if not p.name.endswith("_lit_back.png"))
    total = sum(pack(folder, out, c) for c in cards)
    print(f"{len(cards)} cards, {total // 1024} KB, in {out}")


if __name__ == "__main__":
    main()
