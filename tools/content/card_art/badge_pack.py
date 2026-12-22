"""badge_pack.py <folder of renders> <output folder>: each level badge's picture for the game, <tier>.png: 512 x 640, the emblem
(3 x 3 units of the badge's radius), and under it the row of gems (the emblem's rows 268..396), lit, alone (nhl_level_badge.cpp)."""
import sys
from pathlib import Path

import numpy as np
from PIL import Image
from scipy.ndimage import distance_transform_edt, gaussian_filter

SIZE, ROW, TALL = 512, 268, 128
GEMS = [(-.255 + .17 * i, -.46) for i in range(4)]


def small(im):
    """Halved in premultiplied colour, so edges keep their own."""
    a = np.asarray(im.convert("RGBA"), np.float32) / 255
    a[..., :3] *= a[..., 3:]
    k = im.width // SIZE
    a = a.reshape(SIZE, k, SIZE, k, 4).mean((1, 3))
    a[..., :3] /= np.maximum(a[..., 3:], 1e-4)
    far, near = distance_transform_edt(a[..., 3] < .02, return_indices=True)  # the colours carried a little past the edge: the
    a[..., :3] = np.where((far < 10)[..., None], a[..., :3][near[0], near[1]], 0)  # game's filtering never mixes black in
    return a


src, out = Path(sys.argv[1]), Path(sys.argv[2])
out.mkdir(parents=True, exist_ok=True)
y, x = np.mgrid[0:SIZE, 0:SIZE].astype(np.float32)
ux, uz = (x + .5) / SIZE * 3 - 1.5, 1.5 - (y + .5) / SIZE * 3
stone = np.zeros((SIZE, SIZE), np.float32)
for gx, gz in GEMS:
    stone = np.maximum(stone, np.clip((1.0 - (abs(ux - gx) / .062 + abs(uz - gz) / .080)) * 9 + .5, 0, 1))
for f in sorted(src.glob("badge_*_lit.png")):
    tier = f.stem[6:-4]
    emblem, lit = small(Image.open(src / f"badge_{tier}.png")), small(Image.open(f))
    # The lit stones, and round each its light: their mean colour, fading out.
    colour = (lit[..., :3] * stone[..., None]).sum((0, 1)) / stone.sum()
    light = np.clip(gaussian_filter(stone, 5) * 1.1, 0, 1) * .75
    alpha = stone + light * (1 - stone)
    rgb = (lit[..., :3] * stone[..., None] + colour / colour.max() * (light * (1 - stone))[..., None]) / np.maximum(alpha, 1e-4)[..., None]
    gems = np.dstack([np.where(alpha[..., None] > 1e-3, rgb, colour), alpha])
    sheet = np.concatenate([emblem, gems[ROW:ROW + TALL]], 0)
    Image.fromarray((np.clip(sheet, 0, 1) * 255 + .5).astype("uint8"), "RGBA").save(out / f"{tier}.png", optimize=True)
    print(tier, (out / f"{tier}.png").stat().st_size // 1024, "KB")
